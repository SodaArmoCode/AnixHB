#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace anime {

// One skip segment from AniSkip: type is "op" (opening) or "ed" (ending).
struct SkipSegment {
    double start = 0.0;
    double end = 0.0;
    std::string type;
};

// Resolve a MAL (MyAnimeList) ID by title (and optional year) through Jikan.
// Uses mal_cache.txt; respects the Jikan rate limit (~2-3 req/s).
// Returns 0 on any error (network, rate limit, not found). Never throws.
// If `cancel` is set to true, an in-flight request is aborted early.
int64_t resolve_mal_id(const std::string &title, const std::string &year,
                       const std::atomic<bool> *cancel = nullptr);

// Fetch skip segments from AniSkip v2.
// Uses skip_cache.txt with a 30-day TTL. Returns an empty list on any error.
// `episode_length_seconds` may be 0 when the duration is unknown.
// If `cancel` is set to true, an in-flight request is aborted early.
std::vector<SkipSegment> fetch_skip_times(int64_t mal_id, int episode, int episode_length_seconds,
                                          const std::atomic<bool> *cancel = nullptr);

// Reset the Jikan rate limiter (mostly for tests).
void reset_skip_rate_limit();

}  // namespace anime
