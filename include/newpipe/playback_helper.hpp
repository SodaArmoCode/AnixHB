#pragma once

#include <optional>
#include <string>

#include "anime/anime_catalog_service.hpp"
#include "newpipe/switch_player.hpp"

namespace newpipe {

// Build a PlaybackRequest from an anime stream + channel name.
inline std::optional<PlaybackRequest> build_playback_request(
    const anime::AnimeStream &stream, const std::string &channel) {
    PlaybackRequest request;
    request.title = stream.title;
    request.channel = channel;
    request.url = stream.url;
    request.referer = "";
    request.http_header_fields = "";
    for (const auto &h : stream.headers) {
        if (!request.http_header_fields.empty()) request.http_header_fields += ",";
        request.http_header_fields += h;
    }
    return request;
}

// Queue playback (exits borealis; main.cpp runs the player via run_switch_player).
void queue_playback(const PlaybackRequest &request);

// Take the queued playback request (returns nullopt if none).
std::optional<PlaybackRequest> take_pending_playback();

}  // namespace newpipe
