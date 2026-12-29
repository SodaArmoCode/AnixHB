#pragma once

#include <optional>
#include <string>
#include <vector>

#include "anime/skip_times.hpp"
#include "newpipe/http_client.hpp"
#include "newpipe/models.hpp"

namespace anime {

// A release (anime title) as returned by the Anixart-compatible API.
struct AnimeRelease {
    int64_t id = 0;
    std::string title_ru;
    std::string title_original;
    std::string description;
    std::string year;
    int64_t episodes_released = 0;
    int64_t episodes_total = 0;
    std::string poster_url;   // URL to the cover/poster image
    double grade = 0.0;        // average rating (0..5)
    std::string genres;        // comma-separated genre names

    // Extended fields from /release/{id} (may be empty in list responses).
    std::string category;      // "Сериал", "Фильм", ...
    std::string status_name;   // "Вышел", "Онгоинг", ...
    std::string country;
    std::string director;
    std::string author;
    std::string studio;
    std::string source;        // "манга", "оригинал", ...
    std::string release_date;
    int duration = 0;          // minutes per episode
    int age_rating = 0;
    int64_t votes = 0;         // number of votes for the grade
    int64_t related_id = 0;
    std::string related_name;
    int64_t related_count = 0;
    int last_view_episode = 0; // last watched episode position (0 = none)
    bool is_viewed = false;
    int profile_list_status = 0;
};

// Catalog filter parameters (POST /filter/{page}).
struct AnimeFilter {
    int sort = 3;         // 0 upd desc, 1 grade desc, 2 year desc, 3 popular desc, 4..7 asc
    int status_id = 0;    // 0 any, 1 released, 2 ongoing, 3 announced
    int category_id = 0;  // 0 any, 1 TV, 2 movie, 3 OVA, 6 special
    int year = 0;         // 0 any, otherwise start_year = end_year = year
};

// A dub type (voice-over) for a release.
struct AnimeDubType {
    int64_t id = 0;
    std::string name;
    std::string icon;          // URL of the team logo (may be empty)
    std::string workers;
    int64_t episodes_count = 0;
    int64_t views = 0;
    bool is_sub = false;
    bool pinned = false;
};

// A source (e.g. a specific host/rip) for episodes of a dub type.
struct AnimeSource {
    int64_t id = 0;
    std::string name;
    std::string icon;          // URL of the team logo (may be empty)
    int64_t episodes_count = 0;
    int64_t views = 0;
};

// A single episode with a link to the video page.
struct AnimeEpisode {
    int64_t id = 0;
    int position = 0;          // episode number
    std::string name;
    std::string url;           // link to the video page (hosted on Kodik/OK/Rutube/etc.)
    bool iframe = false;
    bool is_watched = false;
    int64_t source_id = 0;
};

// A resolved stream ready for mpv: a direct URL (+ CDN headers) and a quality label.
struct AnimeStream {
    std::string url;
    std::string quality;       // "1080", "720", "480", "unknown"
    std::vector<std::string> headers;  // Referer, User-Agent, etc. for the CDN
    std::string title;         // episode title for the OSD
    // Opening/ending timecodes returned by the video host (Kodik). Empty when
    // the host has none; the player then falls back to AniList -> AniSkip.
    std::vector<SkipSegment> skip_segments;
};

// Error codes mirroring anixart::Error in anixhblegacy.
enum class Error {
    Ok,
    Network,
    Http,
    BadResponse,
    Api,
    InvalidLogin,
    InvalidPassword,
    Unauthorized,
    Banned,
};

const char *error_text(Error e);

// Logged-in Anixart profile (token from POST /auth/signIn).
struct AnimeProfile {
    int64_t id = 0;
    std::string login;
    std::string token;
};

// ---- Session (token and profile) ----

// Sign in with login and password. On success the token is stored in memory
// and used for all following API requests.
Error sign_in(const std::string &login, const std::string &password, AnimeProfile *out);

// Log out: clears the token in memory and deletes the saved session file.
void clear_session();

// Token state in memory.
bool has_token();
const std::string &current_token();

// Session file on the SD card (sdmc:/switch/anime-player/session.txt).
bool load_saved_session(AnimeProfile *out);
bool save_saved_session(const AnimeProfile &profile);

// ---- Profile lists ----

// List of the current profile. status: 1 watching, 2 planned, 3 completed,
// 4 hold on, 5 dropped. Page starts at 0.
Error get_profile_list(int status, int page, std::vector<AnimeRelease> *out);

// ---- Viewing state ----

// Mark episode as watched up to position (POST /episode/watch/...).
Error mark_watched(int64_t release_id, int64_t source_id, int position);

// Add episode to history (GET /history/add/...).
Error add_history(int64_t release_id, int64_t source_id, int position);

// ---- Catalog (search / releases) ----

// Search anime by query. Returns a page of releases.
Error search(const std::string &query, int page, std::vector<AnimeRelease> *out);

// Filter the catalog (POST /filter/{page}).
Error filter_releases(const AnimeFilter &filter, int page, std::vector<AnimeRelease> *out,
                      int *total_pages = nullptr, int *total_count = nullptr);

// Get release details by ID.
Error get_release(int64_t release_id, AnimeRelease *out);

// Get full release details and its related releases (GET /release/{id}).
Error get_release_full(int64_t release_id, AnimeRelease *out,
                       std::vector<AnimeRelease> *related);

// Get a page of the related releases group (GET /related/{group_id}/{page}).
Error get_related_releases(int64_t group_id, int page, std::vector<AnimeRelease> *out,
                           int *total_count = nullptr);

// Get dub types (voice-overs) for a release.
Error get_dub_types(int64_t release_id, std::vector<AnimeDubType> *out);

// Get sources (hosts) for a release + dub type.
Error get_sources(int64_t release_id, int64_t dub_type_id, std::vector<AnimeSource> *out);

// Get episodes for a release + dub type + source.
Error get_episodes(int64_t release_id, int64_t dub_type_id, int64_t source_id,
                   std::vector<AnimeEpisode> *out);

// ---- Resolver (direct video links) ----

// Resolve an episode URL (e.g. a Kodik/OK/Rutube page) to direct stream links.
// Returns the best-quality stream first (the map is ordered by quality string).
std::optional<AnimeStream> resolve_episode(const AnimeEpisode &episode);

// Check whether a URL is a supported anime-video host (not YouTube).
bool is_anime_url(const std::string &url);

}  // namespace anime
