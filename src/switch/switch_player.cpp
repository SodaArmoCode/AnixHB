#include "newpipe/switch_player.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>
#endif

#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <SDL2/SDL_opengles2.h>
#include <EGL/egl.h>
#include <curl/curl.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

#include "newpipe/log.hpp"
#include "newpipe/osd_font.hpp"
#include "newpipe/playback_helper.hpp"

namespace newpipe {
namespace {

constexpr const char *kUserAgent =
    "Mozilla/5.0 (Nintendo Switch; Anime-Player)";
constexpr double kShortSeekSeconds = 10.0;
constexpr double kLongSeekSeconds = 60.0;
constexpr float kPi = 3.14159265358979323846f;
constexpr int kSpinnerSteps = 36;

std::string skip_seconds_text(double value) {
    char buf[32];
    if (std::fabs(value - std::round(value)) < 0.005) {
        std::snprintf(buf, sizeof(buf), "%.0f", value);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", value);
    }
    return buf;
}

std::string skip_ranges_text(const std::vector<anime::SkipSegment> &segments, const char *type) {
    std::string out;
    for (const auto &seg : segments) {
        if (seg.type != type) continue;
        if (!out.empty()) out += ",";
        out += skip_seconds_text(seg.start) + "," + skip_seconds_text(seg.end);
    }
    return "[" + out + "]";
}

std::string format_time(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) return "--:--";
    int total = static_cast<int>(seconds);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    char buf[32];
    if (h > 0)
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    else
        std::snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    return buf;
}

// X position of the progress bar knob.
std::vector<unsigned char> make_disc_mask(int size) {
    std::vector<unsigned char> coverage(static_cast<size_t>(size) * size, 0);
    const float radius = size / 2.0f;
    for (int py = 0; py < size; py++) {
        for (int px = 0; px < size; px++) {
            int inside = 0;
            for (int sy = 0; sy < 4; sy++) {
                for (int sx = 0; sx < 4; sx++) {
                    const float dx = px + (sx + 0.5f) / 4.0f - radius;
                    const float dy = py + (sy + 0.5f) / 4.0f - radius;
                    inside += dx * dx + dy * dy <= radius * radius ? 1 : 0;
                }
            }
            coverage[static_cast<size_t>(py) * size + px] =
                static_cast<unsigned char>(inside * 255 / 16);
        }
    }
    return coverage;
}

// One step of the spinner: a thin ring with a quarter left open.
std::vector<unsigned char> make_arc_mask(int size, float thickness, float start) {
    std::vector<unsigned char> coverage(static_cast<size_t>(size) * size, 0);
    const float center = size / 2.0f;
    const float middle = center - 1.0f - thickness / 2.0f;
    const float sweep = 1.5f * kPi;
    for (int py = 0; py < size; py++) {
        for (int px = 0; px < size; px++) {
            const float dx = px + 0.5f - center;
            const float dy = py + 0.5f - center;
            const float distance = std::sqrt(dx * dx + dy * dy);
            const float ring =
                std::clamp(thickness / 2.0f + 0.5f - std::fabs(distance - middle), 0.0f, 1.0f);
            if (ring <= 0.0f) continue;
            float angle = std::fmod(std::atan2(dy, dx) - start, 2.0f * kPi);
            if (angle < 0.0f) angle += 2.0f * kPi;
            const float along = angle <= sweep
                                    ? std::min(angle, sweep - angle)
                                    : -std::min(angle - sweep, 2.0f * kPi - angle);
            const float arc = std::clamp(0.5f + along * middle, 0.0f, 1.0f);
            coverage[static_cast<size_t>(py) * size + px] =
                static_cast<unsigned char>(ring * arc * 255.0f);
        }
    }
    return coverage;
}

std::string fit_text(OsdFont &font, const std::string &text, int pixel_height, int max_width) {
    if (font.measure(text, pixel_height) <= max_width) return text;
    std::string cut = text;
    while (!cut.empty()) {
        size_t last = cut.size() - 1;
        while (last > 0 && (static_cast<unsigned char>(cut[last]) & 0xC0) == 0x80) last--;
        cut.erase(last);
        while (!cut.empty() && cut.back() == ' ') cut.pop_back();
        if (font.measure(cut + "…", pixel_height) <= max_width) return cut + "…";
    }
    return "…";
}

// Shared between the render loop and the background thread that asks AniSkip/Jikan.
struct SkipState {
    std::mutex mutex;
    std::vector<anime::SkipSegment> segments;
    bool loaded = false;
    std::atomic<bool> cancel{false};
    // libnx does not support pthread_detach(): std::thread::detach() throws and kills the
    // process. The worker stays joinable and is joined in Player::close().
    std::thread worker;
};

struct Player {
    SDL_Window *window = nullptr;
    SDL_GLContext gl_context = nullptr;
    mpv_handle *mpv = nullptr;
    mpv_render_context *render_ctx = nullptr;
    std::vector<SDL_GameController *> controllers;
    bool has_controller = false;

    std::string title;
    std::string status = "Загрузка видео...";
    std::string error;
    std::string message;  // temporary OSD message (seek, volume, ...)
    std::chrono::steady_clock::time_point message_until;

    OsdFont font;
    bool font_ready = false;
    std::vector<unsigned int> spinner_masks;
    int spinner_size = 0;
    unsigned int knob_mask = 0;
    int knob_size = 0;

    std::atomic<bool> render_update{false};
    bool running = true;
    bool first_frame = false;
    bool paused = false;
    bool failed = false;
    bool finished = false;
    bool osd_pinned = false;
    bool file_loaded = false;
    bool paused_for_cache = false;
    bool seeking = false;
    bool seek_pending = false;  // spinner right after a seek press, before mpv reports
    std::chrono::steady_clock::time_point seek_pending_until;
    bool cache_time_valid = false;
    int cache_state = 0;  // 0..100, buffering progress from mpv
    double cache_time = 0.0;
    double duration = 0.0;
    double position = 0.0;
    double cache_end = 0.0;  // end of the cached range, in seconds from start
    double volume = 100.0;
    double speed = 1.0;
    int video_width = 0;
    int video_height = 0;
    std::chrono::steady_clock::time_point osd_until;

    // Opening/ending skip (AniSkip).
    std::shared_ptr<SkipState> skip_state;
    std::string skip_title;
    std::string skip_original_title;
    std::string skip_english_title;
    std::string skip_year;
    int64_t skip_release_id = 0;
    int skip_episode = 0;
    int skip_duration_seconds = 0;
    std::string skip_op_mode = "manual";
    std::string skip_ed_mode = "manual";
    bool skip_fetch_started = false;
    bool skip_start_waiting = false;
    std::chrono::steady_clock::time_point skip_start_deadline;
    bool skip_loaded_seen = false;
    std::vector<anime::SkipSegment> skip_segments;
    std::vector<bool> skip_done;
    int skip_hint_index = -1;
    bool skip_hint_next = false;  // manual hint proposes the next episode
    int skip_logged_index = -1;
    int next_episode_position = 0;  // 0 = no next episode
    bool confirm_exit = false;      // "+ exit" confirmation dialog
    // Time tolerance for segment borders: pos=start counts as inside,
    // pos=end counts as finished.
    static constexpr double kSkipBoundaryTolerance = 0.05;
    // A part of the episode after the ending shorter than this is a preview
    // stub and does not count as "the episode continues after the ending".
    static constexpr double kMinAfterEdSeconds = 30.0;

    void reveal_osd(int ms = 4000) {
        osd_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    }

    void show_message(const std::string &text, int ms = 2000) {
        message = text;
        message_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        reveal_osd(ms + 500);
    }

    bool osd_visible() const {
        if (!first_frame || failed || paused || osd_pinned) return true;
        if (skip_hint_index >= 0) return true;
        return std::chrono::steady_clock::now() < osd_until ||
               std::chrono::steady_clock::now() < message_until;
    }

    std::string skip_mode_for(const std::string &type) const {
        return type == "op" ? skip_op_mode : skip_ed_mode;
    }

    static std::string skip_word(const std::string &type) {
        return type == "op" ? "опенинг" : "эндинг";
    }

    // Ask for segments in a background thread. Never blocks the UI or first frame.
    // `mpv_length_seconds` is the duration reported by mpv (0 when unknown).
    void start_skip_fetch(int mpv_length_seconds) {
        if (skip_fetch_started) return;
        skip_fetch_started = true;
        if (skip_episode <= 0 || skip_title.empty()) {
            newpipe::logf("skip: disabled ep=%d title_empty=%d", skip_episode,
                          skip_title.empty() ? 1 : 0);
            return;
        }
        if (skip_op_mode == "off" && skip_ed_mode == "off") {
            newpipe::log_line("skip: disabled both modes off");
            return;
        }
        newpipe::log_line("skip: kodik empty, fallback to anilist/aniskip");
        auto state = skip_state;
        if (!state) return;
        const std::string title = skip_title;
        const std::string original = skip_original_title;
        const std::string english = skip_english_title;
        const std::string year = skip_year;
        const int64_t release_id = skip_release_id;
        const int episode = skip_episode;
        // Prefer the API duration; use the mpv duration when the API value is 0.
        int primary_len = skip_duration_seconds > 0 ? skip_duration_seconds : mpv_length_seconds;
        if (primary_len < 0) primary_len = 0;
        // If the API duration differs from mpv, retry once with the mpv duration
        // when the first AniSkip request returns nothing.
        int retry_len = 0;
        if (mpv_length_seconds > 0 && mpv_length_seconds != primary_len) {
            retry_len = mpv_length_seconds;
        }
        const std::string op_mode = skip_op_mode;
        const std::string ed_mode = skip_ed_mode;
        newpipe::logf("skip: fetch start title=%s orig=%s eng=%s year=%s ep=%d len=%d retry_len=%d op=%s ed=%s",
                      title.c_str(), original.c_str(), english.c_str(), year.c_str(), episode,
                      primary_len, retry_len, op_mode.c_str(), ed_mode.c_str());
        try {
            state->worker = std::thread([state, title, original, english, year, release_id,
                                         episode, primary_len, retry_len, op_mode, ed_mode]() {
                // Candidates for the MAL lookup; Russian is ignored for AniList.
                std::vector<std::string> candidates;
                candidates.push_back(original);
                candidates.push_back(english);
                candidates.push_back(title);
                const int64_t mal_id =
                    anime::resolve_mal_id(candidates, year, &state->cancel, release_id);
                if (state->cancel.load()) return;
                if (mal_id <= 0) {
                    newpipe::logf("skip: no mal_id title=%s orig=%s year=%s ep=%d", title.c_str(),
                                  original.c_str(), year.c_str(), episode);
                    return;
                }
                auto segments =
                    anime::fetch_skip_times(mal_id, episode, primary_len, &state->cancel);
                if (segments.empty() && retry_len > 0 && !state->cancel.load()) {
                    newpipe::logf("skip: retry aniskip mal_id=%lld ep=%d len=%d first_len=%d",
                                  (long long)mal_id, episode, retry_len, primary_len);
                    segments = anime::fetch_skip_times(mal_id, episode, retry_len, &state->cancel);
                }
                if (state->cancel.load()) return;
                std::vector<anime::SkipSegment> filtered;
                for (auto &s : segments) {
                    const std::string &mode = s.type == "op" ? op_mode : ed_mode;
                    if (mode == "off") continue;
                    filtered.push_back(s);
                }
                newpipe::logf("skip: loaded mal_id=%lld ep=%d count=%zu", (long long)mal_id,
                              episode, filtered.size());
                std::lock_guard<std::mutex> lock(state->mutex);
                state->segments = std::move(filtered);
                state->loaded = true;
            });
        } catch (...) {
            newpipe::log_line("skip: cannot start worker thread");
        }
    }

    void skip_seek(double end, const std::string &type) {
        if (!mpv) return;
        char target[32];
        std::snprintf(target, sizeof(target), "%.3f", end > 0.0 ? end : 0.0);
        const char *cmd[] = { "seek", target, "absolute", nullptr };
        mpv_command_async(mpv, 0, cmd);
        seek_pending = true;
        seek_pending_until = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        show_message(type == "op" ? "Опенинг пропущен" : "Эндинг пропущен", 2500);
        newpipe::logf("skip: seek end=%.2f pos=%.2f", end, position);
    }

    // True when enough episode runs after the ending segment (post-credits part).
    bool ed_has_content_after(const anime::SkipSegment &seg) const {
        if (!(duration > 1.0) || !std::isfinite(duration)) return true;
        return duration - seg.end >= kMinAfterEdSeconds;
    }

    void start_next_episode() {
        newpipe::logf("player: next episode requested pos=%d", next_episode_position);
        newpipe::queue_next_episode(next_episode_position);
        running = false;
    }

    // Physical A: skip the current manual-mode segment, or pause when outside one.
    bool try_skip_manual() {
        if (!mpv || failed || !file_loaded) return false;
        if (skip_hint_index < 0 || skip_hint_index >= (int)skip_segments.size()) return false;
        const anime::SkipSegment seg = skip_segments[skip_hint_index];
        if (position < seg.start - kSkipBoundaryTolerance ||
            position > seg.end + kSkipBoundaryTolerance)
            return false;
        if (skip_mode_for(seg.type) != "manual") return false;
        if (skip_hint_next && seg.type == "ed" && next_episode_position > 0) {
            if (skip_hint_index < (int)skip_done.size()) skip_done[skip_hint_index] = true;
            newpipe::logf("skip: segment skip_done type=ed mode=manual reason=next_episode");
            skip_hint_index = -1;
            skip_hint_next = false;
            start_next_episode();
            return true;
        }
        if (skip_hint_index < (int)skip_done.size()) skip_done[skip_hint_index] = true;
        newpipe::logf("skip: segment skip_done type=%s mode=manual", seg.type.c_str());
        skip_hint_index = -1;
        newpipe::logf("skip: manual skip type=%s start=%.2f end=%.2f pos=%.2f", seg.type.c_str(),
                      seg.start, seg.end, position);
        skip_seek(seg.end, seg.type);
        return true;
    }

    void update_skip() {
        if (!skip_state) return;
        if (skip_start_waiting && !skip_fetch_started) {
            if (duration > 1.0 && std::isfinite(duration)) {
                skip_start_waiting = false;
                start_skip_fetch((int)std::llround(duration));
            } else if (std::chrono::steady_clock::now() >= skip_start_deadline) {
                skip_start_waiting = false;
                newpipe::log_line("skip: duration unknown, requesting with length=0");
                start_skip_fetch(0);
            }
        }
        bool just_loaded = false;
        if (!skip_loaded_seen) {
            std::lock_guard<std::mutex> lock(skip_state->mutex);
            if (!skip_state->loaded) return;
            skip_segments = skip_state->segments;
            skip_loaded_seen = true;
            just_loaded = true;
            skip_done.assign(skip_segments.size(), false);
            for (const auto &seg : skip_segments) {
                newpipe::logf("skip: segment rearm type=%s reason=segments_loaded",
                              seg.type.c_str());
            }
            skip_hint_index = -1;
            skip_logged_index = -1;
            newpipe::logf("skip: segments ready count=%zu pos=%.2f", skip_segments.size(),
                          position);
        }
        if (skip_segments.empty()) return;
        if (!first_frame || failed || finished || !file_loaded) {
            skip_hint_index = -1;
            return;
        }
        int active = -1;
        for (int i = 0; i < (int)skip_segments.size(); i++) {
            const auto &seg = skip_segments[i];
            const std::string mode = skip_mode_for(seg.type);
            // Symmetric tolerance: pos=start counts as inside, pos=end+0.05 too.
            const bool in_segment = position >= seg.start - kSkipBoundaryTolerance &&
                                    position <= seg.end + kSkipBoundaryTolerance;
            // Manual prompts are offered again after the user rewinds behind the
            // segment. Auto skips once per playback and is not re-armed by rewinds.
            if (mode == "manual" && position < seg.start - kSkipBoundaryTolerance &&
                i < (int)skip_done.size() && skip_done[i]) {
                skip_done[i] = false;
                newpipe::logf("skip: segment rearm type=%s reason=user_rewind", seg.type.c_str());
            }
            if (active < 0 && in_segment) active = i;
        }
        if (just_loaded) {
            // Segments came late (for example at ~4 s); act on the current
            // position at once: auto seeks, manual shows the hint below.
            int auto_seek = 0;
            int manual_prompt = 0;
            if (active >= 0 && !is_seeking() && !show_loading()) {
                const std::string mode = skip_mode_for(skip_segments[active].type);
                if (mode == "auto") {
                    auto_seek = 1;
                } else if (mode == "manual") {
                    manual_prompt = 1;
                }
            }
            newpipe::logf(
                "skip: late segments count=%zu pos=%.2f auto_seek=%d manual_prompt=%d",
                skip_segments.size(), position, auto_seek, manual_prompt);
            if (active >= 0) {
                const auto &seg = skip_segments[active];
                newpipe::logf(
                    "skip: late segments, pos inside segment type=%s start=%.2f end=%.2f "
                    "pos=%.2f mode=%s",
                    seg.type.c_str(), seg.start, seg.end, position,
                    skip_mode_for(seg.type).c_str());
            }
        }
        if (active != skip_logged_index) {
            skip_logged_index = active;
            if (active >= 0) {
                const auto &seg = skip_segments[active];
                newpipe::logf("skip: entered segment type=%s start=%.2f end=%.2f pos=%.2f mode=%s",
                              seg.type.c_str(), seg.start, seg.end, position,
                              skip_mode_for(seg.type).c_str());
                if (seg.type == "ed") {
                    const double tail = (duration > 1.0 && std::isfinite(duration))
                                            ? duration - seg.end : -1.0;
                    newpipe::logf("skip: ed tail_seconds=%.2f next_episode=%d after_ed=%d",
                                  tail, next_episode_position,
                                  ed_has_content_after(seg) ? 1 : 0);
                }
            }
        }
        int hint = -1;
        bool hint_next = false;
        if (active >= 0 && !is_seeking() && !show_loading()) {
            const auto &seg = skip_segments[active];
            const std::string mode = skip_mode_for(seg.type);
            const bool done = active < (int)skip_done.size() && skip_done[active];
            if (mode == "auto" && !done) {
                // Mark the segment before the seek command so the next frame
                // cannot issue a second seek to the same segment.
                if (active < (int)skip_done.size()) skip_done[active] = true;
                newpipe::logf("skip: segment skip_done type=%s mode=auto", seg.type.c_str());
                newpipe::logf("skip: auto skip type=%s start=%.2f end=%.2f pos=%.2f",
                              seg.type.c_str(), seg.start, seg.end, position);
                skip_seek(seg.end, seg.type);
            } else if (mode == "manual" && !done) {
                hint = active;
                // Ending with no real content after it and a next episode
                // available: offer the next episode instead of skipping.
                if (seg.type == "ed" && next_episode_position > 0 &&
                    !ed_has_content_after(seg)) {
                    hint_next = true;
                }
            }
        }
        if (hint_next != skip_hint_next) {
            newpipe::logf("skip: manual hint next_episode=%d pos=%.2f", hint_next ? 1 : 0,
                          position);
        }
        skip_hint_index = hint;
        skip_hint_next = hint_next;
    }

    // Values come from observed mpv properties (drain_mpv_events), so this loop never blocks
    // on mpv while the demuxer waits for the network.
    void update_position() {
        if (cache_time_valid) {
            // demuxer-cache-time is relative to the current position in some builds and
            // absolute in others: take whichever is ahead of us.
            double end = cache_time;
            if (end < position - 1.0) end = position + cache_time;
            cache_end = end;
        }
    }

    bool is_seeking() const {
        return seeking ||
               (seek_pending && std::chrono::steady_clock::now() < seek_pending_until);
    }

    // True while a loading overlay with the spinner must cover the video.
    bool show_loading() const {
        if (failed) return false;
        if (!first_frame) return true;
        return is_seeking() || paused_for_cache || !file_loaded;
    }

    std::string loading_text() const {
        if (is_seeking()) return "Перемотка...";
        if (!file_loaded) return "Подключение к серверу видео...";
        if (paused_for_cache) {
            if (cache_state > 0 && cache_state < 100) {
                return "Буферизация... " + std::to_string(cache_state) + "%";
            }
            return "Буферизация...";
        }
        if (!first_frame) return "Загрузка видео...";
        return "Загрузка видео...";
    }

    void toggle_pause() {
        if (!mpv || !first_frame) return;
        int pause = paused ? 0 : 1;
        mpv_set_property(mpv, "pause", MPV_FORMAT_FLAG, &pause);
        paused = (pause != 0);
        reveal_osd();
        newpipe::logf("player: pause=%d", paused ? 1 : 0);
    }

    void seek_relative(double delta) {
        if (!mpv || (!first_frame && duration <= 0.0)) return;
        char amount[32];
        std::snprintf(amount, sizeof(amount), "%.3f", delta);
        const char *cmd[] = { "seek", amount, "relative", nullptr };
        mpv_command_async(mpv, 0, cmd);
        // Show the spinner at once: mpv reports "seeking" a moment later.
        seek_pending = true;
        seek_pending_until = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        reveal_osd();
        newpipe::logf("player: seek delta=%.1f pos=%.1f dur=%.1f", delta, position, duration);
    }

    void change_volume(double dv) {
        if (!mpv) return;
        volume = std::clamp(volume + dv, 0.0, 100.0);
        double v = volume;
        mpv_set_property(mpv, "volume", MPV_FORMAT_DOUBLE, &v);
        show_message("Громкость: " + std::to_string((int)std::lround(volume)) + "%");
    }

    void cycle_speed() {
        if (!mpv) return;
        if (speed < 1.2) speed = 1.25;
        else if (speed < 1.4) speed = 1.5;
        else if (speed < 1.6) speed = 2.0;
        else speed = 1.0;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f", speed);
        mpv_set_property_string(mpv, "speed", buf);
        show_message("Скорость: " + std::string(buf) + "x");
    }

    void load_media(const std::string &url) {
        newpipe::log_line("player: loadfile");
        const char *cmd[] = { "loadfile", url.c_str(), nullptr };
        int rc = mpv_command(mpv, cmd);
        newpipe::logf("player: loadfile rc=%d", rc);
    }

    void retry() {
        if (!mpv || !render_ctx) return;
        failed = false;
        finished = false;
        first_frame = false;
        file_loaded = false;
        paused = false;
        paused_for_cache = false;
        seeking = false;
        seek_pending = false;
        skip_start_waiting = false;
        skip_segments.clear();
        skip_done.clear();
        skip_hint_index = -1;
        skip_hint_next = false;
        skip_logged_index = -1;
        confirm_exit = false;
        skip_loaded_seen = false;
        cache_time_valid = false;
        cache_time = 0.0;
        cache_state = 0;
        error.clear();
        status = "Загрузка видео...";
        position = 0;
        duration = 0;
        cache_end = 0;
        video_width = 0;
        video_height = 0;
        render_update.store(false);
        mpv_set_property_string(mpv, "pause", "no");
        load_media(url_);
        reveal_osd();
    }

    std::string url_;

    void close() {
        newpipe::log_line("player: close");
        if (skip_state) {
            skip_state->cancel.store(true);
            if (skip_state->worker.joinable()) skip_state->worker.join();
        }
        for (auto *c : controllers) {
            if (c) SDL_GameControllerClose(c);
        }
        controllers.clear();
        if (render_ctx) {
            mpv_render_context_set_update_callback(render_ctx, nullptr, nullptr);
            mpv_render_context_free(render_ctx);
            render_ctx = nullptr;
        }
        if (mpv) {
            mpv_terminate_destroy(mpv);
            mpv = nullptr;
        }
        if (gl_context) {
            font.release();
            SDL_GL_MakeCurrent(window, nullptr);
            SDL_GL_DeleteContext(gl_context);
            gl_context = nullptr;
        }
        if (window) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        SDL_Quit();
    }
};

void *gl_get_proc_address(void *ctx, const char *name) {
    (void)ctx;
    return reinterpret_cast<void *>(eglGetProcAddress(name));
}

void on_mpv_render_update(void *ctx) {
    static_cast<Player *>(ctx)->render_update.store(true);
}

void on_mpv_wakeup(void *ctx) {
    (void)ctx;
}

bool init_mpv(Player &p, const PlaybackRequest &req) {
    newpipe::log_line("player: mpv_create");
    p.mpv = mpv_create();
    if (!p.mpv) {
        p.error = "mpv_create failed";
        return false;
    }

    // The render API renders into our own GL context.
    mpv_set_option_string(p.mpv, "vo", "libmpv");
    mpv_set_option_string(p.mpv, "gpu-api", "opengl");
    mpv_set_option_string(p.mpv, "hwdec", "no");
    mpv_set_option_string(p.mpv, "terminal", "no");
    mpv_set_option_string(p.mpv, "config", "no");
    mpv_set_option_string(p.mpv, "osc", "no");
    mpv_set_option_string(p.mpv, "keep-open", "no");
    mpv_set_option_string(p.mpv, "force-media-title", p.title.c_str());
    mpv_set_option_string(p.mpv, "user-agent", kUserAgent);
    // The Switch has no CA certificate store, so the FFmpeg mbedTLS backend
    // would reject every HTTPS stream.
    mpv_set_option_string(p.mpv, "tls-verify", "no");
    // Streams must be seekable through the cache: with force-seekable=no every seek on HLS
    // reopened the whole stream from the start and stalled for a long time.
    mpv_set_option_string(p.mpv, "force-seekable", "yes");
    mpv_set_option_string(p.mpv, "hr-seek", "no");
    mpv_set_option_string(p.mpv, "hr-seek-framedrop", "yes");
    mpv_set_option_string(p.mpv, "framedrop", "decoder+vo");
    mpv_set_option_string(p.mpv, "profile", "sw-fast");
    // HLS streams: keep a deep cache so seeks inside the cached range are instant, and
    // resume playback soon after a seek.
    mpv_set_option_string(p.mpv, "cache", "yes");
    mpv_set_option_string(p.mpv, "cache-secs", "60");
    mpv_set_option_string(p.mpv, "cache-pause", "yes");
    mpv_set_option_string(p.mpv, "cache-pause-wait", "0.3");
    mpv_set_option_string(p.mpv, "demuxer-max-bytes", "64MiB");
    mpv_set_option_string(p.mpv, "demuxer-max-back-bytes", "32MiB");
    mpv_set_option_string(p.mpv, "network-timeout", "10");
    mpv_set_option_string(p.mpv, "stream-lavf-o",
        "reconnect=1,reconnect_streamed=1,reconnect_delay_max=2");
    mpv_set_option_string(p.mpv, "load-unsafe-playlists", "yes");
    // The whitelist must be bracketed: mpv splits lists on commas.
    mpv_set_option_string(p.mpv, "demuxer-lavf-o",
        "protocol_whitelist=[file,http,https,tcp,tls,crypto,data,subfile]");

    if (!req.http_header_fields.empty()) {
        mpv_set_option_string(p.mpv, "http-header-fields", req.http_header_fields.c_str());
    }
    if (!req.referer.empty()) {
        mpv_set_option_string(p.mpv, "referrer", req.referer.c_str());
    }

    int rc = mpv_initialize(p.mpv);
    newpipe::logf("player: mpv_initialize rc=%d", rc);
    if (rc < 0) {
        p.error = std::string("mpv_initialize failed: ") + mpv_error_string(rc);
        return false;
    }
    mpv_request_log_messages(p.mpv, "info");
    mpv_set_wakeup_callback(p.mpv, &on_mpv_wakeup, &p);
    // Read state with property notifications instead of blocking mpv_get_property() calls in
    // the render loop: a network stall in mpv must not freeze the spinner.
    mpv_observe_property(p.mpv, 1, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(p.mpv, 2, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(p.mpv, 3, "demuxer-cache-time", MPV_FORMAT_DOUBLE);
    mpv_observe_property(p.mpv, 4, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(p.mpv, 5, "paused-for-cache", MPV_FORMAT_FLAG);
    mpv_observe_property(p.mpv, 6, "seeking", MPV_FORMAT_FLAG);
    mpv_observe_property(p.mpv, 7, "cache-buffering-state", MPV_FORMAT_INT64);
    mpv_observe_property(p.mpv, 8, "width", MPV_FORMAT_INT64);
    mpv_observe_property(p.mpv, 9, "height", MPV_FORMAT_INT64);
    return true;
}

bool create_window(Player &p) {
    newpipe::log_line("player: SDL_Init");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) < 0) {
        p.error = "SDL_Init failed: " + std::string(SDL_GetError());
        return false;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

#ifdef __SWITCH__
    const AppletOperationMode mode = appletGetOperationMode();
    int width = mode == AppletOperationMode_Console ? 1920 : 1280;
    int height = mode == AppletOperationMode_Console ? 1080 : 720;
    const Uint32 window_flags = SDL_WINDOW_SHOWN;
#else
    int width = 1280;
    int height = 720;
    const Uint32 window_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_OPENGL;
#endif

    newpipe::logf("player: SDL_CreateWindow %dx%d", width, height);
    p.window = SDL_CreateWindow(p.title.c_str(), 0, 0, width, height, window_flags);
    if (!p.window) {
        p.error = "SDL_CreateWindow failed: " + std::string(SDL_GetError());
        SDL_Quit();
        return false;
    }
    SDL_ShowWindow(p.window);

    newpipe::log_line("player: SDL_GL_CreateContext");
    p.gl_context = SDL_GL_CreateContext(p.window);
    if (!p.gl_context) {
        p.error = "SDL_GL_CreateContext failed: " + std::string(SDL_GetError());
        SDL_DestroyWindow(p.window);
        p.window = nullptr;
        SDL_Quit();
        return false;
    }

    SDL_GL_MakeCurrent(p.window, p.gl_context);
    SDL_GL_SetSwapInterval(1);
    SDL_GameControllerEventState(SDL_ENABLE);

    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_IsGameController(i)) {
            auto *controller = SDL_GameControllerOpen(i);
            if (controller) {
                p.controllers.push_back(controller);
                p.has_controller = true;
            }
        }
    }
    newpipe::logf("player: controllers=%zu", p.controllers.size());

    p.font_ready = p.font.load();
    newpipe::logf("player: osd font ready=%d", p.font_ready ? 1 : 0);
    return true;
}

bool create_render_context(Player &p) {
    newpipe::log_line("player: mpv_render_context_create");
    mpv_opengl_init_params gl_init{ &gl_get_proc_address, nullptr };
    // No ADVANCED_CONTROL: the loop calls mpv_get_property() synchronously, which
    // deadlocks with the video output when advanced control is on.
    mpv_render_param params[] = {
        { MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL) },
        { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init },
        { MPV_RENDER_PARAM_INVALID, nullptr },
    };
    int rc = mpv_render_context_create(&p.render_ctx, p.mpv, params);
    newpipe::logf("player: mpv_render_context_create rc=%d", rc);
    if (rc < 0 || !p.render_ctx) {
        p.error = "mpv_render_context_create failed";
        return false;
    }
    mpv_render_context_set_update_callback(p.render_ctx, &on_mpv_render_update, &p);
    return true;
}

void drain_mpv_events(Player &p) {
    if (!p.mpv) return;
    while (true) {
        mpv_event *ev = mpv_wait_event(p.mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        switch (ev->event_id) {
        case MPV_EVENT_LOG_MESSAGE: {
            auto *msg = static_cast<mpv_event_log_message *>(ev->data);
            if (msg) newpipe::logf("mpv: [%s] %s", msg->prefix ? msg->prefix : "",
                                   msg->text ? msg->text : "");
            break;
        }
        case MPV_EVENT_PROPERTY_CHANGE: {
            auto *pc = static_cast<mpv_event_property *>(ev->data);
            if (!pc || !pc->name) break;
            const char *name = pc->name;
            if (pc->format == MPV_FORMAT_NONE) {
                if (std::strcmp(name, "demuxer-cache-time") == 0) p.cache_time_valid = false;
                break;
            }
            if (std::strcmp(name, "time-pos") == 0 && pc->format == MPV_FORMAT_DOUBLE) {
                p.position = *static_cast<double *>(pc->data);
            } else if (std::strcmp(name, "duration") == 0 && pc->format == MPV_FORMAT_DOUBLE) {
                p.duration = *static_cast<double *>(pc->data);
            } else if (std::strcmp(name, "demuxer-cache-time") == 0 &&
                       pc->format == MPV_FORMAT_DOUBLE) {
                p.cache_time = *static_cast<double *>(pc->data);
                p.cache_time_valid = true;
            } else if (std::strcmp(name, "pause") == 0 && pc->format == MPV_FORMAT_FLAG) {
                p.paused = (*static_cast<int *>(pc->data) != 0);
            } else if (std::strcmp(name, "paused-for-cache") == 0 &&
                       pc->format == MPV_FORMAT_FLAG) {
                const bool value = (*static_cast<int *>(pc->data) != 0);
                if (value != p.paused_for_cache) {
                    newpipe::logf("player: paused-for-cache=%d", value ? 1 : 0);
                }
                p.paused_for_cache = value;
            } else if (std::strcmp(name, "seeking") == 0 && pc->format == MPV_FORMAT_FLAG) {
                const bool value = (*static_cast<int *>(pc->data) != 0);
                if (value != p.seeking) newpipe::logf("player: seeking=%d", value ? 1 : 0);
                p.seeking = value;
                if (!value) p.seek_pending = false;
            } else if (std::strcmp(name, "cache-buffering-state") == 0 &&
                       pc->format == MPV_FORMAT_INT64) {
                p.cache_state = (int)*static_cast<int64_t *>(pc->data);
            } else if (std::strcmp(name, "width") == 0 && pc->format == MPV_FORMAT_INT64) {
                const int w = (int)*static_cast<int64_t *>(pc->data);
                if (w > 0 && w != p.video_width) {
                    p.video_width = w;
                    newpipe::logf("player: video size %dx%d", p.video_width, p.video_height);
                }
            } else if (std::strcmp(name, "height") == 0 && pc->format == MPV_FORMAT_INT64) {
                const int h = (int)*static_cast<int64_t *>(pc->data);
                if (h > 0 && h != p.video_height) {
                    p.video_height = h;
                    newpipe::logf("player: video size %dx%d", p.video_width, p.video_height);
                }
            }
            break;
        }
        case MPV_EVENT_START_FILE:
            newpipe::log_line("player: mpv start file");
            p.file_loaded = false;
            p.status = "Подключение к серверу видео...";
            break;
        case MPV_EVENT_FILE_LOADED: {
            newpipe::log_line("player: mpv file loaded");
            p.file_loaded = true;
            p.seeking = false;
            p.seek_pending = false;
            p.status = "Буферизация...";
            // Start the AniSkip request in the background as soon as the file is open.
            if (!p.skip_fetch_started && p.skip_state) {
                int mpv_len = 0;
                if (p.duration > 1.0 && std::isfinite(p.duration)) {
                    mpv_len = (int)std::llround(p.duration);
                }
                if (p.skip_duration_seconds > 0 || mpv_len > 0) {
                    p.start_skip_fetch(mpv_len);
                } else {
                    p.skip_start_waiting = true;
                    p.skip_start_deadline =
                        std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
                    newpipe::log_line("skip: waiting for duration");
                }
            }
            break;
        }
        case MPV_EVENT_SEEK:
            newpipe::log_line("player: mpv seek started");
            p.seeking = true;
            break;
        case MPV_EVENT_PLAYBACK_RESTART:
            newpipe::log_line("player: mpv playback restart");
            p.seeking = false;
            p.seek_pending = false;
            break;
        case MPV_EVENT_VIDEO_RECONFIG:
            break;
        case MPV_EVENT_END_FILE: {
            auto *ef = static_cast<mpv_event_end_file *>(ev->data);
            int reason = ef ? (int)ef->reason : -1;
            int err = ef ? ef->error : 0;
            newpipe::logf("mpv: end file reason=%d error=%d (%s)", reason, err,
                          mpv_error_string(err));
            if (reason == MPV_END_FILE_REASON_ERROR) {
                p.failed = true;
                char buf[128];
                std::snprintf(buf, sizeof(buf), "Ошибка потока: %s",
                              mpv_error_string(err));
                p.error = buf;
                p.status = "Не удалось открыть видео";
            } else if (reason == MPV_END_FILE_REASON_EOF ||
                       reason == MPV_END_FILE_REASON_STOP ||
                       reason == MPV_END_FILE_REASON_QUIT) {
                if (p.first_frame) {
                    newpipe::log_line("player: playback ended");
                    p.finished = true;
                } else {
                    p.failed = true;
                    p.error = "Видео не загрузилось";
                    p.status = "Не удалось открыть видео";
                }
            }
            break;
        }
        case MPV_EVENT_SHUTDOWN:
            newpipe::log_line("player: mpv shutdown");
            p.running = false;
            break;
        default:
            break;
        }
    }
}

void draw_quad_texture(OsdFont &font, unsigned int tex, int x, int y, int w, int h,
                       int sw, int sh, float r, float g, float b, float a) {
    font.draw_mask(tex, x, y, w, h, sw, sh, r, g, b, a);
}

// Spinning ring centered at (w/2, cy). Returns its size in pixels.
int draw_spinner(Player &p, int w, int h, int cy) {
    const int size = std::max(40, h * 9 / 100);
    if (p.spinner_size != size) {
        p.spinner_masks.clear();
        const float thickness = std::max(3.0f, size / 13.0f);
        for (int i = 0; i < kSpinnerSteps; i++) {
            auto mask = make_arc_mask(size, thickness, 2.0f * kPi * i / kSpinnerSteps);
            p.spinner_masks.push_back(p.font.create_mask(mask.data(), size, size));
        }
        p.spinner_size = size;
    }
    if (!p.spinner_masks.empty()) {
        const size_t step = static_cast<size_t>(
            static_cast<uint64_t>(SDL_GetTicks()) * kSpinnerSteps / 1000) % kSpinnerSteps;
        const int cx = w / 2;
        draw_quad_texture(p.font, p.spinner_masks[step], cx - size / 2, cy - size / 2,
                          size, size, w, h, 1.0f, 1.0f, 1.0f, 0.95f);
    }
    return size;
}

// Black background with a spinning ring, the title and what the player is doing.
void render_loading(Player &p, int w, int h) {
    if (p.font_ready) {
        const int cy = h * 40 / 100;
        const int size = draw_spinner(p, w, h, cy);

        const int title_px = std::max(20, h * 44 / 1000);
        const int status_px = std::max(14, h * 28 / 1000);
        const int max_width = w * 3 / 4;
        const std::string title = fit_text(p.font, p.title, title_px, max_width);
        const int tw = p.font.measure(title, title_px);
        p.font.draw(title, (w - tw) / 2, cy + size / 2 + h * 30 / 1000, title_px, w, h,
                    1.0f, 1.0f, 1.0f);

        const std::string status = fit_text(p.font, p.loading_text(), status_px, max_width);
        const int sw = p.font.measure(status, status_px);
        p.font.draw(status, (w - sw) / 2, cy + size / 2 + h * 30 / 1000 + title_px + 14,
                    status_px, w, h, 0.78f, 0.78f, 0.78f);
    } else {
        // No font: a small white block that moves with a full turn to show the app is alive.
        const int size = std::max(24, h * 6 / 100);
        const float angle = std::fmod(SDL_GetTicks() / 1000.0f, 1.0f) * 2.0f * kPi;
        const int x = w / 2 + static_cast<int>(std::cos(angle) * size * 1.5f) - size / 2;
        const int y = h * 40 / 100 + static_cast<int>(std::sin(angle) * size * 1.5f) - size / 2;
        p.font.fill(x, y, size, size, w, h, 1.0f, 1.0f, 1.0f, 0.9f);
    }
}

// Dark overlay over the video with the spinner and the current step (seek, buffering, ...).
void render_loading_overlay(Player &p, int w, int h) {
    if (!p.font_ready) return;
    p.font.fill(0, 0, w, h, w, h, 0.0f, 0.0f, 0.0f, 0.62f);
    const int cy = h * 42 / 100;
    const int size = draw_spinner(p, w, h, cy);
    const int status_px = std::max(18, h * 32 / 1000);
    const int max_width = w * 3 / 4;
    const std::string status = fit_text(p.font, p.loading_text(), status_px, max_width);
    const int sw = p.font.measure(status, status_px);
    p.font.draw(status, (w - sw) / 2, cy + size / 2 + h * 36 / 1000, status_px, w, h,
                1.0f, 1.0f, 1.0f);
}

// Error text centered on black, with hints.
void render_error(Player &p, int w, int h) {
    if (!p.font_ready) return;
    const int title_px = std::max(20, h * 42 / 1000);
    const int body_px = std::max(16, h * 30 / 1000);
    const int hint_px = std::max(14, h * 26 / 1000);
    const int max_width = w * 3 / 4;
    const std::string title = "Не удалось воспроизвести";
    int tw = p.font.measure(title, title_px);
    p.font.draw(title, (w - tw) / 2, h * 36 / 100, title_px, w, h, 1.0f, 1.0f, 1.0f);
    std::string body = fit_text(p.font, p.error, body_px, max_width);
    int bw = p.font.measure(body, body_px);
    p.font.draw(body, (w - bw) / 2, h * 36 / 100 + title_px + 16, body_px, w, h,
                0.8f, 0.8f, 0.8f);
    const std::string hints = "A: повторить    B: выход";
    int hw = p.font.measure(hints, hint_px);
    p.font.draw(hints, (w - hw) / 2, h * 36 / 100 + title_px + 16 + body_px + 30, hint_px, w, h,
                0.62f, 0.62f, 0.62f);
}

// Bottom info bar: title, status line, progress bar, times and button hints.
void render_osd(Player &p, int w, int h) {
    if (!p.font_ready) return;
    const int bottom_shade = h * 26 / 100;
    const int top_shade = h * 16 / 100;
    p.font.fade(0, 0, w, top_shade, w, h, 0.0f, 0.0f, 0.0f, 0.55f, true);
    p.font.fade(0, h - bottom_shade, w, bottom_shade, w, h, 0.0f, 0.0f, 0.0f, 0.88f, false);

    const int margin = w * 5 / 100;
    const int title_px = std::max(18, h * 34 / 1000);
    const std::string title = fit_text(p.font, p.title, title_px, w - margin * 2);
    p.font.draw(title, margin, h - bottom_shade + h * 3 / 100, title_px, w, h, 1.0f, 1.0f, 1.0f);

    // Status line: temporary message, or pause / buffering / speed / volume.
    const auto now = std::chrono::steady_clock::now();
    std::string line;
    if (now < p.message_until && !p.message.empty()) {
        line = p.message;
    } else if (p.paused) {
        line = "Пауза";
    } else if (p.finished) {
        line = "Просмотр завершён";
    } else if (p.is_seeking()) {
        line = "Перемотка...";
    } else if (p.paused_for_cache || !p.file_loaded) {
        line = p.file_loaded ? "Буферизация..." : "Подключение к серверу видео...";
    }
    if (line.empty() && p.speed != 1.0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "Скорость %.2fx", p.speed);
        line = buf;
    }
    const int status_px = std::max(14, h * 27 / 1000);
    if (!line.empty()) {
        p.font.draw(fit_text(p.font, line, status_px, w - margin * 2), margin,
                    h - bottom_shade + h * 3 / 100 + title_px + 8, status_px, w, h, 0.95f, 0.78f,
                    0.25f);
    }

    // Manual skip hint: shown while the play position is inside an op/ed segment.
    if (p.skip_hint_index >= 0 && p.skip_hint_index < (int)p.skip_segments.size()) {
        const auto &seg = p.skip_segments[p.skip_hint_index];
        const std::string hint = p.skip_hint_next
                                     ? std::string("A — следующая серия")
                                     : std::string("A — пропустить ") + Player::skip_word(seg.type);
        const int hint_px = std::max(18, h * 36 / 1000);
        const int hint_w = p.font.measure(hint, hint_px);
        p.font.fill((w - hint_w) / 2 - 24, h * 4 / 100 - 10, hint_w + 48, hint_px + 34, w, h, 0.0f,
                    0.0f, 0.0f, 0.62f);
        p.font.draw(hint, (w - hint_w) / 2, h * 4 / 100 + 4, hint_px, w, h, 0.95f, 0.78f, 0.25f);
    }

    // Progress bar.
    const int bar_y = h - margin / 2 - h * 9 / 100;
    const int bar_w = w - margin * 2;
    const int bar_h = std::max(4, h / 160);
    p.font.fill(margin, bar_y, bar_w, bar_h, w, h, 1.0f, 1.0f, 1.0f, 0.28f);
    double frac = 0.0;
    if (p.duration > 0.0 && std::isfinite(p.duration)) {
        frac = std::clamp(p.position / p.duration, 0.0, 1.0);
    }
    double buffered = 0.0;
    if (p.duration > 0.0 && p.cache_end > p.position) {
        buffered = std::clamp(p.cache_end / p.duration, 0.0, 1.0);
    }
    if (buffered > frac) {
        p.font.fill(margin, bar_y, static_cast<int>(bar_w * buffered), bar_h, w, h, 1.0f, 1.0f, 1.0f,
                    0.42f);
    }
    const int played_w = static_cast<int>(bar_w * frac);
    if (played_w > 0) {
        p.font.fill(margin, bar_y, played_w, bar_h, w, h, 1.0f, 0.16f, 0.16f, 1.0f);
    }
    const int knob = std::max(10, h / 45);
    if (p.knob_size != knob) {
        auto mask = make_disc_mask(knob);
        p.knob_mask = p.font.create_mask(mask.data(), knob, knob);
        p.knob_size = knob;
    }
    if (p.knob_mask) {
        p.font.draw_mask(p.knob_mask, margin + played_w - knob / 2, bar_y + bar_h / 2 - knob / 2,
                         knob, knob, w, h, 1.0f, 0.16f, 0.16f, 1.0f);
    }

    // Times and hints.
    const int time_px = std::max(14, h * 26 / 1000);
    const std::string elapsed = format_time(p.position);
    const std::string total = p.duration > 0.0 ? format_time(p.duration) : "--:--";
    p.font.draw(elapsed, margin, bar_y + bar_h + 8, time_px, w, h, 1.0f, 1.0f, 1.0f);
    const int total_w = p.font.measure(total, time_px);
    p.font.draw(total, w - margin - total_w, bar_y + bar_h + 8, time_px, w, h, 1.0f, 1.0f, 1.0f);
    const std::string hints = "A: пауза  B: выход  X: скорость  +: выход  D-pad: -10/+10 c, громкость";
    const std::string fitted = fit_text(p.font, hints, time_px, w - margin * 2);
    const int hints_w = p.font.measure(fitted, time_px);
    p.font.draw(fitted, (w - hints_w) / 2, bar_y + bar_h + 8, time_px, w, h, 0.7f, 0.7f, 0.7f);
}

void render_exit_confirm(Player &p, int w, int h) {
    if (!p.font_ready) return;
    p.font.fill(0, 0, w, h, w, h, 0.0f, 0.0f, 0.0f, 0.72f);
    const int box_w = w * 48 / 100;
    const int box_h = h * 26 / 100;
    const int x = (w - box_w) / 2;
    const int y = (h - box_h) / 2;
    p.font.fill(x, y, box_w, box_h, w, h, 0.12f, 0.12f, 0.12f, 0.98f);
    const int title_px = std::max(20, h * 42 / 1000);
    const int hint_px = std::max(16, h * 30 / 1000);
    const std::string title = "Выйти из просмотра?";
    const int tw = p.font.measure(title, title_px);
    p.font.draw(title, (w - tw) / 2, y + box_h * 26 / 100, title_px, w, h, 1.0f, 1.0f, 1.0f);
    const std::string hints = "A — выйти    B — отмена";
    const int hw = p.font.measure(hints, hint_px);
    p.font.draw(hints, (w - hw) / 2, y + box_h * 58 / 100, hint_px, w, h, 0.78f, 0.78f,
                0.78f);
}

void render_frame(Player &p) {
    int w = 1280, h = 720;
    SDL_GL_GetDrawableSize(p.window, &w, &h);

    glViewport(0, 0, w, h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (p.first_frame) {
        mpv_opengl_fbo fbo{};
        fbo.fbo = 0;
        fbo.w = w;
        fbo.h = h;
        fbo.internal_format = 0;

        int flip_y = 1;
        mpv_render_param params[] = {
            { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
            { MPV_RENDER_PARAM_FLIP_Y, &flip_y },
            { MPV_RENDER_PARAM_INVALID, nullptr },
        };
        mpv_render_context_render(p.render_ctx, params);
    }

    if (p.failed) {
        render_error(p, w, h);
    } else if (!p.first_frame) {
        render_loading(p, w, h);
    } else if (p.show_loading()) {
        render_loading_overlay(p, w, h);
    } else if (p.osd_visible()) {
        render_osd(p, w, h);
    }

    if (p.confirm_exit) render_exit_confirm(p, w, h);

    SDL_GL_SwapWindow(p.window);
}

void handle_controller_button(Player &p, Uint8 button, bool &force_redraw) {
    force_redraw = true;
    if (p.confirm_exit) {
        // Confirmation dialog: physical A (SDL B) exits, physical B (SDL A) or "+" cancels.
        if (button == SDL_CONTROLLER_BUTTON_B) {
            newpipe::log_line("player: exit confirmed");
            p.confirm_exit = false;
            p.running = false;
        } else if (button == SDL_CONTROLLER_BUTTON_A ||
                   button == SDL_CONTROLLER_BUTTON_START) {
            newpipe::log_line("player: exit cancelled");
            p.confirm_exit = false;
        }
        return;
    }
    if (p.failed) {
        // SDL names Switch buttons by position: SDL B is the physical A, SDL A the physical B.
        if (button == SDL_CONTROLLER_BUTTON_B) {
            p.retry();
        } else if (button == SDL_CONTROLLER_BUTTON_A ||
                   button == SDL_CONTROLLER_BUTTON_START) {
            p.running = false;
        }
        return;
    }
    switch (button) {
    case SDL_CONTROLLER_BUTTON_A:  // physical B
        p.running = false;
        break;
    case SDL_CONTROLLER_BUTTON_B:  // physical A
        if (!p.try_skip_manual()) p.toggle_pause();
        break;
    case SDL_CONTROLLER_BUTTON_X:
        p.cycle_speed();
        break;
    case SDL_CONTROLLER_BUTTON_Y:
        p.osd_pinned = !p.osd_pinned;
        p.reveal_osd();
        break;
    case SDL_CONTROLLER_BUTTON_START:
        newpipe::log_line("player: exit dialog opened");
        p.confirm_exit = true;
        p.reveal_osd();
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
        p.change_volume(5);
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        p.change_volume(-5);
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
        p.seek_relative(-kShortSeekSeconds);
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
        p.seek_relative(kShortSeekSeconds);
        break;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
        p.seek_relative(-kLongSeekSeconds);
        break;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        p.seek_relative(kLongSeekSeconds);
        break;
    default:
        break;
    }
}

void handle_joystick_button(Player &p, Uint8 button, bool &force_redraw) {
    force_redraw = true;
    newpipe::logf("player: joystick button=%u", static_cast<unsigned int>(button));
    // Switch HID bit order on the SDL joystick: 0 A, 1 B, 2 X, 3 Y, 6 L, 7 R, 8 ZL, 9 ZR,
    // 10 Plus, 11 Minus, 12 left, 13 up, 14 right, 15 down.
    if (p.confirm_exit) {
        if (button == 0) {
            newpipe::log_line("player: exit confirmed");
            p.confirm_exit = false;
            p.running = false;
        } else if (button == 1 || button == 9 || button == 10) {
            newpipe::log_line("player: exit cancelled");
            p.confirm_exit = false;
        }
        return;
    }
    if (p.failed) {
        if (button == 0) {
            p.retry();
        } else if (button == 1 || button == 9) {
            p.running = false;
        }
        return;
    }
    switch (button) {
    case 0:  // A
        if (!p.try_skip_manual()) p.toggle_pause();
        break;
    case 1:  // B
        p.running = false;
        break;
    case 2:  // X
        p.cycle_speed();
        break;
    case 3:  // Y
        p.osd_pinned = !p.osd_pinned;
        p.reveal_osd();
        break;
    case 10:  // Plus
        newpipe::log_line("player: exit dialog opened");
        p.confirm_exit = true;
        p.reveal_osd();
        break;
    case 13:
        p.change_volume(5);
        break;
    case 15:
        p.change_volume(-5);
        break;
    case 12:
        p.seek_relative(-kShortSeekSeconds);
        break;
    case 14:
        p.seek_relative(kShortSeekSeconds);
        break;
    case 6:
        p.seek_relative(-kLongSeekSeconds);
        break;
    case 7:
        p.seek_relative(kLongSeekSeconds);
        break;
    default:
        break;
    }
}

void handle_hat(Player &p, Uint8 hat, bool &force_redraw) {
    if (hat & SDL_HAT_LEFT) {
        p.seek_relative(-kShortSeekSeconds);
        force_redraw = true;
    } else if (hat & SDL_HAT_RIGHT) {
        p.seek_relative(kShortSeekSeconds);
        force_redraw = true;
    } else if (hat & SDL_HAT_UP) {
        p.change_volume(5);
        force_redraw = true;
    } else if (hat & SDL_HAT_DOWN) {
        p.change_volume(-5);
        force_redraw = true;
    }
}

}  // namespace

bool run_switch_player(const PlaybackRequest &request, std::string &error) {
    Player p;
    p.title = request.title.empty() ? "Anime Player" : request.title;
    p.url_ = request.url;

    p.skip_state = std::make_shared<SkipState>();
    p.skip_title = request.skip_title;
    p.skip_original_title = request.skip_original_title;
    p.skip_english_title = request.skip_english_title;
    p.skip_year = request.skip_year;
    p.skip_release_id = request.skip_release_id;
    p.skip_episode = request.skip_episode;
    p.skip_duration_seconds = request.skip_duration_seconds;
    p.next_episode_position = request.next_episode_position;
    auto valid_mode = [](const std::string &mode) {
        return mode == "off" || mode == "manual" || mode == "auto";
    };
    p.skip_op_mode = valid_mode(request.skip_op_mode) ? request.skip_op_mode : "manual";
    p.skip_ed_mode = valid_mode(request.skip_ed_mode) ? request.skip_ed_mode : "manual";
    if (request.skip_prefetched && !request.skip_segments.empty()) {
        p.skip_state->segments = request.skip_segments;
        p.skip_state->loaded = true;
        p.skip_fetch_started = true;
        if (request.skip_from_kodik) {
            newpipe::logf("skip: kodik segments used count=%zu op=%s ed=%s",
                          request.skip_segments.size(),
                          skip_ranges_text(request.skip_segments, "op").c_str(),
                          skip_ranges_text(request.skip_segments, "ed").c_str());
        } else {
            newpipe::logf("skip: prefetched count=%zu op=%s ed=%s", request.skip_segments.size(),
                          skip_ranges_text(request.skip_segments, "op").c_str(),
                          skip_ranges_text(request.skip_segments, "ed").c_str());
        }
    } else if (!request.skip_segments.empty()) {
        p.skip_state->segments = request.skip_segments;
        p.skip_state->loaded = true;
        p.skip_fetch_started = true;
        newpipe::logf("skip: using %zu preset segments", request.skip_segments.size());
    }

    if (!create_window(p)) {
        error = p.error;
        return false;
    }

    if (!init_mpv(p, request)) {
        error = p.error;
        p.close();
        return false;
    }

    if (!create_render_context(p)) {
        error = p.error;
        p.close();
        return false;
    }

    p.load_media(request.url);
    p.reveal_osd(4000);

    // Show the loading screen before the loop starts.
    render_frame(p);

    bool force_redraw = true;
    Uint32 last_second = SDL_GetTicks();
    SDL_Event e;
    while (p.running) {
        drain_mpv_events(p);

        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                p.running = false;
                break;
            }
            if (p.has_controller) {
                if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                    handle_controller_button(p, e.cbutton.button, force_redraw);
                }
            } else {
                if (e.type == SDL_JOYBUTTONDOWN) {
                    handle_joystick_button(p, e.jbutton.button, force_redraw);
                } else if (e.type == SDL_JOYHATMOTION) {
                    handle_hat(p, e.jhat.value, force_redraw);
                }
            }
        }

        if (p.finished && p.first_frame) {
            break;
        }

        p.update_position();
        p.update_skip();

        bool frame_ready = p.render_update.exchange(false);
        if (p.render_ctx) {
            if (mpv_render_context_update(p.render_ctx) & MPV_RENDER_UPDATE_FRAME) {
                frame_ready = true;
            }
        }

        if (!p.first_frame && !p.failed && p.video_width > 0 && p.video_height > 0) {
            p.first_frame = true;
            p.reveal_osd(3500);
            newpipe::logf("player: first frame drawn size=%dx%d", p.video_width, p.video_height);
            frame_ready = true;
        }

        const bool animating = p.show_loading() || p.failed ||
                               (p.osd_visible() && p.paused);
        const Uint32 now = SDL_GetTicks();
        bool ticked = false;
        if (now - last_second >= 250) {
            last_second = now;
            ticked = true;
        }
        if (frame_ready || force_redraw || animating || ticked) {
            render_frame(p);
            force_redraw = false;
        }

        SDL_Delay(8);
    }

    newpipe::logf("player: loop exit frames_ok");
    p.close();
    return p.error.empty();
}

}  // namespace newpipe
