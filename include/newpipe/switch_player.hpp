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
    // True when skip_segments were prefetched before the player started.
    // The player then uses them at once and does not start a background fetch.
    bool skip_prefetched = false;
    // True when skip_segments came from the video host (Kodik timecodes).
    bool skip_from_kodik = false;
    std::string skip_title;           // Russian title (displayed)
    std::string skip_original_title;  // original title, tried first for MAL lookup
    std::string skip_english_title;   // English title, tried second (may be empty)
    std::string skip_year;
    int64_t skip_release_id = 0;     // Anixart release id (diagnostics only)
    int skip_episode = 0;
    // Position of the next episode in the list (0 = no next episode).
    int next_episode_position = 0;
    int skip_duration_seconds = 0;  // 0 = unknown, taken from the stream later
    std::string skip_op_mode = "manual";
    std::string skip_ed_mode = "manual";
};

// Launch mpv to play the given request. Returns false on error.
bool run_switch_player(const PlaybackRequest &request, std::string &error);

}  // namespace newpipe
