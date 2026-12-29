#pragma once

#include <string>

namespace newpipe {

// Returns the path to the app's folder on the SD card (e.g. sdmc:/switch/anime-player/).
std::string app_folder_path();

// Returns the path to a file inside the app's folder.
std::string app_file_path(const std::string &file_name);

// Copies any legacy data from switch_newpipe_* folders into the app folder.
// Returns the number of files copied.
int prepare_app_folder();

}  // namespace newpipe
