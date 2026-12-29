#pragma once

#include <string>
#include <vector>

#include "anime/skip_times.hpp"

namespace newpipe {

struct PlaybackRequest {
    std::string title;
    std::string channel;
    std::string url;
    std::string referer;
    std::string http_header_fields;
    std::string reel_sequence;

    // Opening/ending skip data. When skip_segments is empty, the player fetches
    // them in the background from AniSkip (MAL ID is resolved by title/year).
    std::vector<anime::SkipSegment> skip_segments;
    std::string skip_title;
    std::string skip_year;
    int skip_episode = 0;
    int skip_duration_seconds = 0;  // 0 = unknown, taken from the stream later
    std::string skip_op_mode = "manual";
    std::string skip_ed_mode = "manual";
};

// Launch mpv to play the given request. Returns false on error.
bool run_switch_player(const PlaybackRequest &request, std::string &error);

}  // namespace newpipe
