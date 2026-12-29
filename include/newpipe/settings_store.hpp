#pragma once

#include <string>

namespace newpipe {

struct AppSettings {
    std::string language = "en";
    std::string startup_tab = "catalog";
    // Skip modes: "off", "manual" or "auto".
    std::string skip_op_mode = "manual";
    std::string skip_ed_mode = "manual";
};

class SettingsStore {
public:
    static SettingsStore &instance();

    const AppSettings &settings() const { return settings_; }

    bool load(std::string *error_message = nullptr);
    bool save(std::string *error_message = nullptr);

private:
    AppSettings settings_;
};

}  // namespace newpipe
