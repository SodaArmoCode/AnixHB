#pragma once

#include <string>

namespace newpipe {

// Translate a key using borealis' i18n system (strings/ directory).
std::string tr(const char *key, const std::string &arg1 = {});

}  // namespace newpipe
