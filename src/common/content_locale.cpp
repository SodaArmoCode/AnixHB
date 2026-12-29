#include "newpipe/content_locale.hpp"

#include <string>

namespace newpipe {

std::string content_hl() {
    return "en";
}

std::string content_gl() {
    return "US";
}

std::string locale_from_setting(const std::string &language) {
    if (language.empty() || language == "en") return "en";
    if (language == "ru") return "ru";
    if (language == "tr") return "tr";
    if (language == "ko") return "ko";
    return "en";
}

}  // namespace newpipe
