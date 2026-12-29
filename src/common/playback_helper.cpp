#include "newpipe/playback_helper.hpp"

#include "newpipe/log.hpp"

#include <mutex>

namespace newpipe {

namespace {

std::optional<PlaybackRequest> g_pending_playback;
std::mutex g_pending_mutex;
int g_next_episode_position = 0;

}  // namespace

void queue_playback(const PlaybackRequest &request) {
    std::lock_guard<std::mutex> lock(g_pending_mutex);
    newpipe::logf("anime: queue_playback url=%s", request.url.c_str());
    g_pending_playback = request;
}

std::optional<PlaybackRequest> take_pending_playback() {
    std::lock_guard<std::mutex> lock(g_pending_mutex);
    auto result = std::move(g_pending_playback);
    g_pending_playback = std::nullopt;
    return result;
}

void queue_next_episode(int position) {
    std::lock_guard<std::mutex> lock(g_pending_mutex);
    newpipe::logf("anime: queue_next_episode pos=%d", position);
    g_next_episode_position = position;
}

int take_next_episode_position() {
    std::lock_guard<std::mutex> lock(g_pending_mutex);
    int result = g_next_episode_position;
    g_next_episode_position = 0;
    return result;
}

}  // namespace newpipe
