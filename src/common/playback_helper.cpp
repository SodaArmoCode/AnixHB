#include "newpipe/playback_helper.hpp"

#include "newpipe/log.hpp"

#include <mutex>

namespace newpipe {

namespace {

std::optional<PlaybackRequest> g_pending_playback;
std::mutex g_pending_mutex;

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

}  // namespace newpipe
