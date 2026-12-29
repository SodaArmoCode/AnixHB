#include "activity/anime_watch_activity.hpp"

#include "anime/anime_cards.hpp"
#include "anime/anime_resolver.hpp"
#include "anime/skip_times.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"
#include "newpipe/playback_helper.hpp"
#include "newpipe/settings_store.hpp"

#include <borealis.hpp>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>

namespace anime {

// Prefetch state shared with the joinable worker thread (libnx has no detach).
struct SkipPrefetch {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;
    int64_t mal_id = 0;
    std::vector<anime::SkipSegment> segments;
    std::atomic<bool> cancel{false};
    std::thread worker;
};

namespace {

constexpr int kSkipPrefetchTimeoutMs = 2500;

std::string skip_seconds(double value) {
    char buf[32];
    if (std::fabs(value - std::round(value)) < 0.005) {
        std::snprintf(buf, sizeof(buf), "%.0f", value);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", value);
    }
    return buf;
}

std::string skip_ranges(const std::vector<anime::SkipSegment> &segments, const char *type) {
    std::string out;
    for (const auto &seg : segments) {
        if (seg.type != type) continue;
        if (!out.empty()) out += ",";
        out += skip_seconds(seg.start) + "," + skip_seconds(seg.end);
    }
    return "[" + out + "]";
}

const brls::ButtonStyle kRowStyle = {
    .shadowType              = brls::ShadowType::GENERIC,
    .hideHighlightBackground = false,
    .highlightPadding        = "",
    .borderThickness         = "",
    .enabledBackgroundColor  = "color/anime_card",
    .enabledLabelColor       = "brls/text",
    .enabledBorderColor      = "",
    .disabledBackgroundColor = "brls/button/default_disabled_background",
    .disabledLabelColor      = "brls/button/default_disabled_text",
    .disabledBorderColor     = "",
};

std::string release_title(const AnimeRelease &r) {
    return r.title_ru.empty() ? r.title_original : r.title_ru;
}

std::string episodes_word(int64_t count) {
    if (count <= 0) return "эпизодов";
    int n100 = (int)(count % 100);
    int n10 = (int)(count % 10);
    if (n100 >= 11 && n100 <= 14) return "эпизодов";
    if (n10 == 1) return "эпизод";
    if (n10 >= 2 && n10 <= 4) return "эпизода";
    return "эпизодов";
}

std::string episodes_text(int64_t count) {
    return std::to_string(count) + " " + episodes_word(count);
}

// 815000 -> "815K", 1200000 -> "1.2M".
std::string views_text(int64_t views) {
    if (views <= 0) return "";
    char buf[32];
    if (views >= 1000000) {
        std::snprintf(buf, sizeof(buf), "%.1fM", (double)views / 1000000.0);
    } else if (views >= 1000) {
        std::snprintf(buf, sizeof(buf), "%.0fK", (double)views / 1000.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld", (long long)views);
    }
    return buf;
}

std::string first_letter_upper(const std::string &s) {
    for (char c : s) {
        if (std::isalpha((unsigned char)c)) {
            return std::string(1, (char)std::toupper((unsigned char)c));
        }
    }
    return "?";
}

std::mutex g_return_mutex;
bool g_has_return_state = false;
WatchReturnState g_return_state;

}  // namespace

void save_watch_return_state(const WatchReturnState &state) {
    std::lock_guard<std::mutex> lock(g_return_mutex);
    g_return_state = state;
    g_has_return_state = true;
}

bool take_watch_return_state(WatchReturnState *out) {
    std::lock_guard<std::mutex> lock(g_return_mutex);
    if (!g_has_return_state) return false;
    if (out) *out = g_return_state;
    g_has_return_state = false;
    return true;
}

void set_watch_return_autoplay(int position) {
    std::lock_guard<std::mutex> lock(g_return_mutex);
    if (!g_has_return_state) return;
    g_return_state.autoplay_position = position;
}

AnimeWatchActivity::AnimeWatchActivity(AnimeRelease release)
    : release_(std::move(release)), alive_(std::make_shared<bool>(true)) {}

AnimeWatchActivity::AnimeWatchActivity(WatchReturnState state)
    : release_(std::move(state.release)),
      dub_types_(std::move(state.dub_types)),
      sources_(std::move(state.sources)),
      episodes_(std::move(state.episodes)),
      dub_sel_(state.dub_sel),
      source_sel_(state.source_sel),
      step_(static_cast<Step>(state.step)),
      alive_(std::make_shared<bool>(true)),
      restored_(true),
      autoplay_position_(state.autoplay_position) {}

AnimeWatchActivity::~AnimeWatchActivity() {
    if (alive_) *alive_ = false;
    cancel_prefetch();
    if (prefetch_) {
        if (prefetch_->worker.joinable()) prefetch_->worker.join();
        prefetch_.reset();
    }
    animator_.clear();
}

void AnimeWatchActivity::cancel_prefetch() {
    if (prefetch_) prefetch_->cancel.store(true);
}

std::shared_ptr<SkipPrefetch> AnimeWatchActivity::start_skip_prefetch(const AnimeEpisode &ep) {
    auto pf = std::make_shared<SkipPrefetch>();
    const auto &settings = newpipe::SettingsStore::instance().settings();
    const std::string op_mode = settings.skip_op_mode;
    const std::string ed_mode = settings.skip_ed_mode;
    const std::string title = release_title(release_);
    const std::string original = release_.title_original;
    const std::string year = release_.year;
    const int64_t release_id = release_.id;
    const int episode = ep.position;
    const int duration = release_.duration > 0 ? (int)(release_.duration * 60) : 0;

    if (episode <= 0 || title.empty() || (op_mode == "off" && ed_mode == "off")) {
        newpipe::logf("skip: prefetch skipped ep=%d title_empty=%d both_off=%d", episode,
                      title.empty() ? 1 : 0, (op_mode == "off" && ed_mode == "off") ? 1 : 0);
        pf->done = true;
        return pf;
    }

    newpipe::logf(
        "skip: prefetch start title=%s orig=%s year=%s release_id=%lld ep=%d len=%d op=%s ed=%s",
        title.c_str(), original.c_str(), year.c_str(), (long long)release_id, episode, duration,
        op_mode.c_str(), ed_mode.c_str());

    try {
        pf->worker = std::thread([pf, title, original, year, release_id, episode, duration,
                                  op_mode, ed_mode]() {
            int64_t mal_id = 0;
            std::vector<anime::SkipSegment> filtered;
            try {
                std::vector<std::string> candidates;
                candidates.push_back(original);
                candidates.push_back("");
                candidates.push_back(title);
                mal_id = anime::resolve_mal_id(candidates, year, &pf->cancel, release_id);
                if (!pf->cancel.load() && mal_id > 0) {
                    auto segments =
                        anime::fetch_skip_times(mal_id, episode, duration, &pf->cancel);
                    for (auto &s : segments) {
                        const std::string &mode = s.type == "op" ? op_mode : ed_mode;
                        if (mode == "off") continue;
                        filtered.push_back(s);
                    }
                }
            } catch (...) {
                newpipe::log_line("skip: prefetch worker exception");
                mal_id = 0;
                filtered.clear();
            }
            const bool canceled = pf->cancel.load();
            if (!canceled) {
                if (mal_id <= 0) {
                    newpipe::logf("skip: prefetch no mal_id ep=%d", episode);
                } else if (filtered.empty()) {
                    newpipe::logf("skip: prefetch empty mal_id=%lld ep=%d", (long long)mal_id,
                                  episode);
                } else {
                    newpipe::logf("skip: prefetch ready mal_id=%lld count=%zu op=%s ed=%s",
                                  (long long)mal_id, filtered.size(),
                                  skip_ranges(filtered, "op").c_str(),
                                  skip_ranges(filtered, "ed").c_str());
                }
            }
            {
                std::lock_guard<std::mutex> lock(pf->mutex);
                if (!canceled && mal_id > 0 && !filtered.empty()) {
                    pf->mal_id = mal_id;
                    pf->segments = std::move(filtered);
                    pf->ok = true;
                }
                pf->done = true;
            }
            pf->cv.notify_all();
        });
    } catch (...) {
        newpipe::log_line("skip: prefetch cannot start worker thread");
        pf->done = true;
    }
    return pf;
}

brls::View *AnimeWatchActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(24, 60, 0, 60);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    auto *header = new brls::Label();
    header->setText("Смотреть");
    header->setFontSize(32);
    root->addView(header);

    auto *subtitle = new brls::Label();
    subtitle->setText(release_title(release_));
    subtitle->setFontSize(18);
    subtitle->setTextColor(nvgRGB(160, 160, 160));
    subtitle->setMarginTop(2);
    subtitle->setMarginBottom(10);
    root->addView(subtitle);

    step_label_ = new brls::Label();
    step_label_->setText("Выберите озвучку");
    step_label_->setFontSize(23);
    step_label_->setTextColor(nvgRGB(62, 166, 255));
    step_label_->setMarginBottom(8);
    root->addView(step_label_);

    status_label_ = new brls::Label();
    status_label_->setText("");
    status_label_->setFontSize(18);
    status_label_->setTextColor(nvgRGB(160, 160, 160));
    status_label_->setMarginBottom(6);
    root->addView(status_label_);

    auto *scroll = new brls::ScrollingFrame();
    scroll->setGrow(1);
    scroll->setWidthPercentage(100);

    list_box_ = new brls::Box(brls::Axis::COLUMN);
    list_box_->setWidthPercentage(100);
    list_box_->setAlignItems(brls::AlignItems::FLEX_START);
    list_box_->setPaddingRight(20);
    list_box_->setPaddingBottom(60);
    scroll->setContentView(list_box_);
    root->addView(scroll);

    return root;
}

void AnimeWatchActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [this](brls::View *) {
                             go_back();
                             return true;
                         });

    newpipe::register_exit_dialog(this);

    newpipe::logf("anime_watch_activity: content available release=%lld restored=%d",
                  (long long)release_.id, restored_ ? 1 : 0);
    if (restored_) {
        restored_ = false;
        loading_ = false;
        rebuild_content(true);
        const int autoplay = autoplay_position_;
        autoplay_position_ = 0;
        if (autoplay > 0) {
            for (const auto &ep : episodes_) {
                if (ep.position != autoplay || ep.url.empty()) continue;
                newpipe::logf("anime_watch: restored autoplay ep=%d", autoplay);
                auto alive = alive_;
                AnimeEpisode copy = ep;
                brls::delay(200, [this, alive, copy]() {
                    if (!alive || !*alive) return;
                    play_episode(copy);
                });
                break;
            }
        }
        return;
    }
    load_dub_types();
}

void AnimeWatchActivity::go_back() {
    if (loading_ || playing_) return;
    if (step_ == Step::Dub) {
        brls::Application::popActivity(brls::TransitionAnimation::NONE);
        return;
    }
    if (step_ == Step::Source) {
        step_ = Step::Dub;
        rebuild_content(true);
        return;
    }
    step_ = Step::Source;
    rebuild_content(true);
}

void AnimeWatchActivity::load_dub_types() {
    if (loading_) return;
    loading_ = true;
    step_ = Step::Dub;
    if (status_label_) status_label_->setText("Загрузка озвучек...");

    auto alive = alive_;
    int64_t rid = release_.id;
    newpipe::logf("anime_watch: load_dub_types release=%lld", (long long)rid);

    brls::async([this, alive, rid]() {
        std::vector<AnimeDubType> types;
        Error e = get_dub_types(rid, &types);
        brls::sync([this, alive, e, types]() mutable {
            if (!alive || !*alive) return;
            loading_ = false;
            newpipe::logf("anime_watch: load_dub_types done error=%d count=%zu", (int)e, types.size());
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка: ") + error_text(e));
                return;
            }
            dub_types_ = types;
            if (dub_types_.empty()) {
                if (status_label_) status_label_->setText("Озвучки не найдены");
                return;
            }
            if (status_label_) status_label_->setText("");
            rebuild_content(true);
        });
    });
}

void AnimeWatchActivity::load_sources(int type_index) {
    if (loading_) return;
    if (type_index < 0 || type_index >= (int)dub_types_.size()) return;
    dub_sel_ = type_index;
    source_sel_ = -1;
    sources_.clear();
    episodes_.clear();
    step_ = Step::Source;
    loading_ = true;
    rebuild_content(false);
    if (status_label_) status_label_->setText("Загрузка источников...");

    auto alive = alive_;
    int64_t rid = release_.id;
    int64_t tid = dub_types_[type_index].id;
    newpipe::logf("anime_watch: load_sources release=%lld type=%lld", (long long)rid, (long long)tid);

    brls::async([this, alive, rid, tid]() {
        std::vector<AnimeSource> srcs;
        Error e = get_sources(rid, tid, &srcs);
        brls::sync([this, alive, e, srcs]() mutable {
            if (!alive || !*alive) return;
            loading_ = false;
            newpipe::logf("anime_watch: load_sources done error=%d count=%zu", (int)e, srcs.size());
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка: ") + error_text(e));
                return;
            }
            sources_ = srcs;
            if (sources_.empty()) {
                if (status_label_) status_label_->setText("Источники не найдены");
                return;
            }
            if (status_label_) status_label_->setText("");
            rebuild_content(true);
        });
    });
}

void AnimeWatchActivity::load_episodes(int source_index) {
    if (loading_) return;
    if (source_index < 0 || source_index >= (int)sources_.size()) return;
    if (dub_sel_ < 0 || dub_sel_ >= (int)dub_types_.size()) return;
    source_sel_ = source_index;
    episodes_.clear();
    step_ = Step::Episode;
    loading_ = true;
    rebuild_content(false);
    if (status_label_) status_label_->setText("Загрузка серий...");

    auto alive = alive_;
    int64_t rid = release_.id;
    int64_t tid = dub_types_[dub_sel_].id;
    int64_t sid = sources_[source_index].id;
    newpipe::logf("anime_watch: load_episodes release=%lld type=%lld source=%lld",
                  (long long)rid, (long long)tid, (long long)sid);

    brls::async([this, alive, rid, tid, sid]() {
        std::vector<AnimeEpisode> eps;
        Error e = get_episodes(rid, tid, sid, &eps);
        brls::sync([this, alive, e, eps]() mutable {
            if (!alive || !*alive) return;
            loading_ = false;
            newpipe::logf("anime_watch: load_episodes done error=%d count=%zu", (int)e, eps.size());
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка: ") + error_text(e));
                return;
            }
            episodes_ = eps;
            if (episodes_.empty()) {
                if (status_label_) status_label_->setText("Серии не найдены");
                return;
            }
            if (status_label_) status_label_->setText("");
            rebuild_content(true);
        });
    });
}

void AnimeWatchActivity::rebuild_content(bool focus_first) {
    if (!list_box_) return;
    animator_.clear();
    list_box_->clearViews();

    brls::Button *first_button = nullptr;

    // ---- Shared row builder: logo / initial, title, subtitle, right text ----
    auto make_row = [this, &first_button](const std::string &name, const std::string &icon_url,
                                          const std::string &sub, const std::string &right,
                                          float height, bool round_badge) {
        auto *btn = new brls::Button();
        btn->setStyle(&kRowStyle);
        btn->setAxis(brls::Axis::ROW);
        btn->setAlignItems(brls::AlignItems::CENTER);
        btn->setJustifyContent(brls::JustifyContent::FLEX_START);
        btn->setPadding(12, 16, 12, 16);
        btn->setWidth(1120);
        btn->setHeight(height);
        btn->setCornerRadius(12);
        btn->setHighlightCornerRadius(12);
        btn->setMarginBottom(8);
        if (auto *lbl = dynamic_cast<brls::Label *>(btn->getView("brls/button/label"))) {
            lbl->setVisibility(brls::Visibility::GONE);
        }

        auto *logo_box = new brls::Box(brls::Axis::ROW);
        logo_box->setDimensions(68, 68);
        logo_box->setAlignItems(brls::AlignItems::CENTER);
        logo_box->setJustifyContent(brls::JustifyContent::CENTER);
        logo_box->setBackgroundColor(nvgRGB(28, 28, 28));
        logo_box->setCornerRadius(round_badge ? 34 : 10);
        btn->addView(logo_box);

        if (!icon_url.empty()) {
            auto *logo = new brls::Image();
            logo->setDimensions(round_badge ? 40 : 68, round_badge ? 40 : 68);
            logo->setScalingType(brls::ImageScalingType::FILL);
            logo->setCornerRadius(round_badge ? 20 : 10);
            logo->setBackgroundColor(nvgRGB(28, 28, 28));
            logo_box->addView(logo);
            load_poster_image(icon_url, logo, alive_);
        } else {
            auto *letter = new brls::Label();
            letter->setText(first_letter_upper(name));
            letter->setFontSize(round_badge ? 20 : 28);
            letter->setTextColor(nvgRGB(200, 200, 200));
            logo_box->addView(letter);
        }

        auto *texts = new brls::Box(brls::Axis::COLUMN);
        texts->setGrow(1);
        texts->setMarginLeft(18);
        texts->setAlignItems(brls::AlignItems::FLEX_START);
        texts->setJustifyContent(brls::JustifyContent::CENTER);
        btn->addView(texts);

        auto *name_lbl = new brls::Label();
        name_lbl->setText(name);
        name_lbl->setFontSize(22);
        name_lbl->setTextColor(nvgRGB(241, 241, 241));
        name_lbl->setSingleLine(true);
        name_lbl->setWidth(700);
        texts->addView(name_lbl);

        if (!sub.empty()) {
            auto *sub_lbl = new brls::Label();
            sub_lbl->setText(sub);
            sub_lbl->setFontSize(16);
            sub_lbl->setTextColor(nvgRGB(160, 160, 160));
            sub_lbl->setMarginTop(2);
            texts->addView(sub_lbl);
        }

        if (!right.empty()) {
            auto *right_lbl = new brls::Label();
            right_lbl->setText(right);
            right_lbl->setFontSize(18);
            right_lbl->setTextColor(nvgRGB(160, 160, 160));
            right_lbl->setMarginLeft(12);
            btn->addView(right_lbl);
        }

        list_box_->addView(btn);
        if (!first_button) first_button = btn;
        return btn;
    };

    int anim_index = 0;

    if (step_ == Step::Dub) {
        if (step_label_) step_label_->setText("Выберите озвучку");
        for (int i = 0; i < (int)dub_types_.size(); i++) {
            const auto &t = dub_types_[i];
            std::string sub = episodes_text(t.episodes_count);
            if (t.is_sub) sub += " • субтитры";
            std::string right = t.views > 0 ? views_text(t.views) : "";
            if (t.pinned) right = right.empty() ? "★" : right + "  ★";
            auto *btn = make_row(t.name, t.icon, sub, right, 96, false);
            animator_.animate(btn, anim_index++, alive_);
            auto alive = alive_;
            int idx = i;
            btn->registerClickAction([this, alive, idx](brls::View *) {
                if (!alive || !*alive) return true;
                load_sources(idx);
                return true;
            });
        }
    } else if (step_ == Step::Source) {
        if (step_label_) {
            std::string sel = (dub_sel_ >= 0 && dub_sel_ < (int)dub_types_.size())
                                  ? " • " + dub_types_[dub_sel_].name : "";
            step_label_->setText("Выберите источник" + sel);
        }
        for (int i = 0; i < (int)sources_.size(); i++) {
            const auto &s = sources_[i];
            std::string right = s.views > 0 ? views_text(s.views) : "";
            auto *btn = make_row(s.name, s.icon, episodes_text(s.episodes_count), right, 96, false);
            animator_.animate(btn, anim_index++, alive_);
            auto alive = alive_;
            int idx = i;
            btn->registerClickAction([this, alive, idx](brls::View *) {
                if (!alive || !*alive) return true;
                load_episodes(idx);
                return true;
            });
        }
    } else {
        if (step_label_) {
            std::string sel;
            if (dub_sel_ >= 0 && dub_sel_ < (int)dub_types_.size()) sel = dub_types_[dub_sel_].name;
            if (source_sel_ >= 0 && source_sel_ < (int)sources_.size()) {
                if (!sel.empty()) sel += " • ";
                sel += sources_[source_sel_].name;
            }
            step_label_->setText(sel.empty() ? "Серии" : "Серии • " + sel);
        }
        for (const auto &ep : episodes_) {
            std::string name = ep.name.empty() ? ("Серия " + std::to_string(ep.position)) : ep.name;
            std::string right = ep.is_watched ? "просмотрено" : "";
            auto *btn = make_row(name, "", "", right, 72, true);
            if (ep.is_watched) {
                // Paint the watched mark blue: the last label is the right-side text.
                if (auto *right_lbl = dynamic_cast<brls::Label *>(btn->getChildren().back())) {
                    right_lbl->setTextColor(nvgRGB(62, 166, 255));
                }
            }
            animator_.animate(btn, anim_index++, alive_);
            AnimeEpisode copy = ep;
            auto alive = alive_;
            btn->registerClickAction([this, alive, copy](brls::View *) {
                if (!alive || !*alive) return true;
                play_episode(copy);
                return true;
            });
        }
    }

    list_box_->invalidate();

    if (focus_first && first_button) {
        brls::Application::giveFocus(first_button);
    }
}

void AnimeWatchActivity::play_episode(const AnimeEpisode &ep) {
    if (loading_ || playing_) return;
    if (ep.url.empty()) {
        if (status_label_) status_label_->setText("У серии нет ссылки на видео");
        return;
    }
    playing_ = true;
    if (status_label_) status_label_->setText("Разрешение ссылки...");
    newpipe::logf("anime_watch: play episode %d url=%s", ep.position, ep.url.c_str());

    // Drop a prefetch from an earlier tap. A new one starts only after the
    // resolve, when the host (Kodik) gave no timecodes of its own.
    if (prefetch_) {
        prefetch_->cancel.store(true);
        if (prefetch_->worker.joinable()) prefetch_->worker.join();
        prefetch_.reset();
    }

    auto alive = alive_;
    AnimeEpisode copy = ep;
    int64_t release_id = release_.id;
    brls::async([this, alive, copy, release_id]() {
        // Mark the episode watched on the server before the UI quits for the player.
        if (has_token()) {
            Error w = mark_watched(release_id, copy.source_id, copy.position);
            Error h = add_history(release_id, copy.source_id, copy.position);
            newpipe::logf("anime_watch: watched release=%lld source=%lld pos=%d mark=%d history=%d",
                          (long long)release_id, (long long)copy.source_id, copy.position,
                          (int)w, (int)h);
        }
        auto stream = anime::resolve_episode(copy);
        brls::sync([this, alive, stream, copy]() {
            if (!alive || !*alive) return;
            playing_ = false;
            if (!stream.has_value()) {
                if (status_label_) status_label_->setText("Не удалось получить ссылку на видео");
                brls::Application::notify("Не удалось получить ссылку на видео");
                return;
            }
            // Kodik timecodes win: no AniList/AniSkip requests in that case.
            std::shared_ptr<SkipPrefetch> prefetch;
            if (stream->skip_segments.empty()) {
                prefetch = start_skip_prefetch(copy);
                prefetch_ = prefetch;
            }
            open_player(*stream, copy, prefetch);
        });
    });
}

void AnimeWatchActivity::open_player(const AnimeStream &stream, const AnimeEpisode &ep,
                                     const std::shared_ptr<SkipPrefetch> &prefetch) {
    newpipe::PlaybackRequest request;
    request.title = stream.title;
    request.channel = release_title(release_);
    request.url = stream.url;
    request.referer = "";
    request.http_header_fields = "";
    for (const auto &h : stream.headers) {
        if (!request.http_header_fields.empty()) request.http_header_fields += ",";
        request.http_header_fields += h;
    }

    // Data for opening/ending skip (resolved and fetched in the player in the background).
    request.skip_title = release_title(release_);
    request.skip_original_title = release_.title_original;
    // AnimeRelease has no English title field; the lookup tries original -> Russian.
    request.skip_english_title = "";
    request.skip_year = release_.year;
    request.skip_release_id = release_.id;
    request.skip_episode = ep.position;
    // release_.duration is minutes per episode from the API; 0 means unknown.
    request.skip_duration_seconds = release_.duration > 0 ? release_.duration * 60 : 0;
    const auto &settings = newpipe::SettingsStore::instance().settings();
    request.skip_op_mode = settings.skip_op_mode;
    request.skip_ed_mode = settings.skip_ed_mode;

    // Kodik timecodes have priority: use them at once, without any AniList or
    // AniSkip requests. Otherwise fall back to the prefetched AniList -> AniSkip
    // chain (or the player's own background fetch).
    if (!stream.skip_segments.empty()) {
        std::vector<anime::SkipSegment> filtered;
        for (const auto &seg : stream.skip_segments) {
            const std::string &mode = seg.type == "op" ? request.skip_op_mode : request.skip_ed_mode;
            if (mode == "off") continue;
            filtered.push_back(seg);
        }
        request.skip_segments = std::move(filtered);
        request.skip_prefetched = true;
        request.skip_from_kodik = true;
        newpipe::logf("skip: kodik segments used count=%zu op=%s ed=%s",
                      request.skip_segments.size(),
                      skip_ranges(request.skip_segments, "op").c_str(),
                      skip_ranges(request.skip_segments, "ed").c_str());
    } else {
        newpipe::log_line("skip: kodik empty, fallback to anilist/aniskip");
        // Wait for the prefetch, but not longer than the timeout. On timeout the
        // player falls back to its own background fetch.
        if (prefetch) {
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(kSkipPrefetchTimeoutMs);
            std::unique_lock<std::mutex> lock(prefetch->mutex);
            const bool ready = prefetch->cv.wait_until(lock, deadline,
                                                       [&prefetch]() { return prefetch->done; });
            if (!ready) {
                lock.unlock();
                prefetch->cancel.store(true);
                newpipe::logf("skip: prefetch timeout waited_ms=%d", kSkipPrefetchTimeoutMs);
            } else if (prefetch->ok && !prefetch->segments.empty()) {
                request.skip_segments = prefetch->segments;
                request.skip_prefetched = true;
                newpipe::logf("skip: prefetch applied mal_id=%lld count=%zu",
                              (long long)prefetch->mal_id, request.skip_segments.size());
            } else {
                newpipe::log_line("skip: prefetch not available, background fetch will run");
            }
        }
    }

    // Next episode in the current list (0 = none). The player offers it at the ending
    // when no episode content follows the ending.
    int next_pos = 0;
    for (size_t i = 0; i + 1 < episodes_.size(); i++) {
        if (episodes_[i].position != ep.position) continue;
        if (!episodes_[i + 1].url.empty()) next_pos = episodes_[i + 1].position;
        break;
    }
    request.next_episode_position = next_pos;

    // Save the screen state so the app returns to the episode list after the player.
    WatchReturnState state;
    state.release = release_;
    state.dub_types = dub_types_;
    state.sources = sources_;
    state.episodes = episodes_;
    state.dub_sel = dub_sel_;
    state.source_sel = source_sel_;
    state.step = (int)Step::Episode;
    state.autoplay_position = 0;
    save_watch_return_state(state);

    newpipe::logf("anime_watch: queue playback url=%s headers=%s skip_title=%s orig=%s year=%s ep=%d dur=%d next=%d op=%s ed=%s",
                  request.url.c_str(), request.http_header_fields.c_str(),
                  request.skip_title.c_str(), request.skip_original_title.c_str(),
                  request.skip_year.c_str(), request.skip_episode, request.skip_duration_seconds,
                  request.next_episode_position, request.skip_op_mode.c_str(),
                  request.skip_ed_mode.c_str());

    newpipe::queue_playback(request);
    brls::Application::quit();
}

}  // namespace anime
