#include "newpipe/runtime.hpp"
#include "newpipe/i18n.hpp"

#include <borealis.hpp>

namespace newpipe {

void init_runtime() {
    // Nothing to initialise yet.
}

std::string tr(const char *key, const std::string &arg1) {
    if (!key) return {};
    std::string raw = brls::internal::getRawStr(key);
    if (raw.empty()) raw = key;
    if (!arg1.empty()) {
        size_t pos = raw.find("{}");
        if (pos != std::string::npos) {
            raw.replace(pos, 2, arg1);
        }
    }
    return raw;
}

}  // namespace newpipe
