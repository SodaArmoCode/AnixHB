#pragma once

#include <cstdio>
#include <string>

namespace newpipe {

inline FILE *&log_stream() {
    static FILE *stream = nullptr;
    return stream;
}

inline void init_log_file(const char *path) {
    if (log_stream()) return;
    log_stream() = std::fopen(path, "w");
}

inline FILE *log_file() {
    return log_stream();
}

inline void log_write(const char *text) {
    std::printf("%s", text);
    std::fflush(stdout);
    if (log_stream()) {
        std::fputs(text, log_stream());
        std::fflush(log_stream());
    }
}

inline void log_line(const char *message) {
    std::string line(message ? message : "");
    line += '\n';
    log_write(line.c_str());
}

template <typename... Args>
inline void logf(const char *format, Args... args) {
    char buf[2048];
    std::snprintf(buf, sizeof(buf), format, args...);
    log_line(buf);
}

}  // namespace newpipe
