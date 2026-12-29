#pragma once

#include <string>

namespace newpipe {

// The YouTube-style content language/region codes derived from the UI locale.
std::string content_hl();
std::string content_gl();

// Convert a stored language setting to a BCP-47 locale string.
std::string locale_from_setting(const std::string &language);

}  // namespace newpipe
