#pragma once

#include <string>

namespace newpipe {

struct AppSettings {
    std::string language = "en";
    std::string startup_tab = "catalog";
    // Skip modes: "off", "manual" or "auto".
    std::string skip_op_mode = "manual";
    std::string skip_ed_mode = "manual";
    // MAL ID lookup source: "anilist" (default) or "jikan" (Jikan v4-compatible API).
    std::string mal_lookup_source = "anilist";
    // Base URL used only when mal_lookup_source is "jikan".
    // Empty by default; set it to a Jikan v4-compatible URL without a rebuild.
    std::string mal_lookup_base_url = "";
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
