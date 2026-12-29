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

// MAL IDs are resolved through AniList GraphQL (https://graphql.anilist.co) by
// default. Set "mal_lookup_source": "jikan" in settings.json to use a
// Jikan v4-compatible API instead; its URL is "mal_lookup_base_url".
extern const char *const kDefaultMalLookupBaseUrl;

// Resolve a MAL (MyAnimeList) ID by title (and optional year).
// Uses mal_cache.txt; respects the lookup rate limit (~2-3 req/s).
// Returns 0 on any error (network, rate limit, not found). Never throws.
// If `cancel` is set to true, an in-flight request is aborted early.
int64_t resolve_mal_id(const std::string &title, const std::string &year,
                       const std::atomic<bool> *cancel = nullptr);

// Resolve a MAL ID trying titles in order (e.g. original, English, Russian).
// Empty and duplicate titles are skipped. "Not found" moves on to the next
// title; a network error stops the lookup. Returns 0 if nothing is found.
int64_t resolve_mal_id(const std::vector<std::string> &titles_in_order,
                       const std::string &year, const std::atomic<bool> *cancel = nullptr,
                       int64_t release_id = 0);

// Fetch skip segments from AniSkip v2.
// Uses skip_cache.txt with a 30-day TTL. Empty results are not cached.
// `episode_length_seconds` may be 0 when the duration is unknown.
// If `cancel` is set to true, an in-flight request is aborted early.
std::vector<SkipSegment> fetch_skip_times(int64_t mal_id, int episode, int episode_length_seconds,
                                          const std::atomic<bool> *cancel = nullptr);

// Reset the MAL lookup rate limiter (mostly for tests).
void reset_skip_rate_limit();

}  // namespace anime
