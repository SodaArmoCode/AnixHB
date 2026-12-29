#include "newpipe/settings_store.hpp"
#include "newpipe/app_paths.hpp"

#include <cstdio>
#include <fstream>
#include <string>

namespace newpipe {

static const char *kSettingsFile = "settings.json";

SettingsStore &SettingsStore::instance() {
    static SettingsStore store;
    return store;
}

bool SettingsStore::load(std::string *error_message) {
    std::string path = app_file_path(kSettingsFile);
    std::ifstream file(path);
    if (!file.is_open()) {
        if (error_message) *error_message = "settings file not found, using defaults";
        return false;
    }

    // Minimal JSON parser for settings: just read "language" and "startup_tab".
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    auto find_str = [&](const char *key) -> std::string {
        size_t pos = content.find(key);
        if (pos == std::string::npos) return {};
        size_t colon = content.find(':', pos);
        if (colon == std::string::npos) return {};
        size_t quote = content.find('"', colon + 1);
        if (quote == std::string::npos) return {};
        size_t end_quote = content.find('"', quote + 1);
        if (end_quote == std::string::npos) return {};
        return content.substr(quote + 1, end_quote - quote - 1);
    };

    settings_.language = find_str("\"language\"");
    if (settings_.language.empty()) settings_.language = "en";
    settings_.startup_tab = find_str("\"startup_tab\"");
    if (settings_.startup_tab.empty()) settings_.startup_tab = "catalog";

    auto valid_mode = [](const std::string &mode) {
        return mode == "off" || mode == "manual" || mode == "auto";
    };
    settings_.skip_op_mode = find_str("\"skip_op_mode\"");
    if (!valid_mode(settings_.skip_op_mode)) settings_.skip_op_mode = "manual";
    settings_.skip_ed_mode = find_str("\"skip_ed_mode\"");
    if (!valid_mode(settings_.skip_ed_mode)) settings_.skip_ed_mode = "manual";

    settings_.mal_lookup_source = find_str("\"mal_lookup_source\"");
    if (settings_.mal_lookup_source != "anilist" && settings_.mal_lookup_source != "jikan") {
        settings_.mal_lookup_source = "anilist";
    }

    settings_.mal_lookup_base_url = find_str("\"mal_lookup_base_url\"");
    if (settings_.mal_lookup_base_url.rfind("https://", 0) != 0 &&
        settings_.mal_lookup_base_url.rfind("http://", 0) != 0) {
        settings_.mal_lookup_base_url.clear();
    }
    // Old builds wrote a default URL that is no longer used; drop it so the
    // field stays empty unless the user sets a Jikan-compatible URL by hand.
    if (settings_.mal_lookup_base_url.find("tenrai.org") != std::string::npos) {
        settings_.mal_lookup_base_url.clear();
    }

    return true;
}

bool SettingsStore::save(std::string *error_message) {
    std::string path = app_file_path(kSettingsFile);
    std::ofstream file(path);
    if (!file.is_open()) {
        if (error_message) *error_message = "cannot open settings file for writing";
        return false;
    }
    file << "{\n";
    file << "  \"language\": \"" << settings_.language << "\",\n";
    file << "  \"startup_tab\": \"" << settings_.startup_tab << "\",\n";
    file << "  \"skip_op_mode\": \"" << settings_.skip_op_mode << "\",\n";
    file << "  \"skip_ed_mode\": \"" << settings_.skip_ed_mode << "\",\n";
    file << "  \"mal_lookup_source\": \"" << settings_.mal_lookup_source << "\",\n";
    file << "  \"mal_lookup_base_url\": \"" << settings_.mal_lookup_base_url << "\"\n";
    file << "}\n";
    return true;
}

}  // namespace newpipe
