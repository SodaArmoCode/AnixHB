#include "newpipe/app_paths.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>

#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace newpipe {

std::string app_folder_path() {
#if defined(__SWITCH__)
    return "sdmc:/switch/anime-player/";
#else
    return "./";
#endif
}

std::string app_file_path(const std::string &file_name) {
    return app_folder_path() + file_name;
}

int prepare_app_folder() {
    // On Switch, ensure the app folder exists. On desktop, nothing to copy.
#if defined(__SWITCH__)
    const char *path = "sdmc:/switch/anime-player";
    if (mkdir(path, 0777) != 0) {
        // May already exist; ignore.
    }
#endif
    return 0;
}

}  // namespace newpipe
