#pragma once

#include "anime/anime_catalog_service.hpp"

#include <optional>
#include <string>
#include <vector>

namespace anime {

// Resolve an episode URL (e.g. a Kodik/OK/Rutube page) to direct stream links.
// Returns the best-quality stream first (the map is ordered by quality string).
std::optional<AnimeStream> resolve_episode(const AnimeEpisode &episode);

// Check whether a URL is a supported anime-video host (not YouTube).
bool is_anime_url(const std::string &url);

}  // namespace anime
