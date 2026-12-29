#include "anime/skip_times.hpp"

#include "newpipe/app_paths.hpp"
#include "newpipe/http_client.hpp"
#include "newpipe/log.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// Minimal JSON parser (subset: objects, arrays, strings, numbers, bool, null)
// ---------------------------------------------------------------------------

struct JsonValue {
    enum class Type { Null, Object, Array, String, Number, BoolTrue, BoolFalse };
    Type type = Type::Null;
    std::string str;
    double number = 0.0;
    std::map<std::string, JsonValue> object;
    std::vector<JsonValue> array;
};

struct JsonParser {
    const char *p = nullptr;
    const char *end = nullptr;

    char peek() const { return (p < end) ? *p : '\0'; }
    char next() { return (p < end) ? *p++ : '\0'; }

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    }

    bool expect(char c) {
        skip_ws();
        if (peek() == c) {
            next();
            return true;
        }
        return false;
    }

    bool parse_string(JsonValue &out) {
        skip_ws();
        if (peek() != '"') return false;
        next();
        std::string s;
        while (p < end) {
            char c = next();
            if (c == '"') {
                out.type = JsonValue::Type::String;
                out.str = std::move(s);
                return true;
            }
            if (c == '\\') {
                if (p >= end) return false;
                char esc = next();
                switch (esc) {
                case '"': s += '"'; break;
                case '\\': s += '\\'; break;
                case '/': s += '/'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u': {
                    // Keep non-ASCII escapes out of our keys; skip the 4 hex digits.
                    for (int i = 0; i < 4 && p < end; i++) next();
                    s += '?';
                    break;
                }
                default: s += esc; break;
                }
            } else {
                s += c;
            }
        }
        return false;
    }

    bool parse_number(JsonValue &out) {
        skip_ws();
        const char *start = p;
        if (peek() == '-') p++;
        while (p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' ||
                           *p == '+' || *p == '-')) {
            p++;
        }
        if (p == start) return false;
        out.type = JsonValue::Type::Number;
        out.number = std::strtod(start, nullptr);
        return true;
    }

    bool parse_literal(JsonValue &out) {
        skip_ws();
        if (p + 4 <= end && std::strncmp(p, "true", 4) == 0) {
            p += 4;
            out.type = JsonValue::Type::BoolTrue;
            return true;
        }
        if (p + 5 <= end && std::strncmp(p, "false", 5) == 0) {
            p += 5;
            out.type = JsonValue::Type::BoolFalse;
            return true;
        }
        if (p + 4 <= end && std::strncmp(p, "null", 4) == 0) {
            p += 4;
            out.type = JsonValue::Type::Null;
            return true;
        }
        return false;
    }

    bool parse_object(JsonValue &out) {
        skip_ws();
        if (!expect('{')) return false;
        out.type = JsonValue::Type::Object;
        if (expect('}')) return true;
        while (p < end) {
            JsonValue key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (!expect(':')) return false;
            JsonValue val;
            if (!parse_value(val)) return false;
            out.object[key.str] = std::move(val);
            skip_ws();
            if (expect('}')) return true;
            if (!expect(',')) return false;
        }
        return false;
    }

    bool parse_array(JsonValue &out) {
        skip_ws();
        if (!expect('[')) return false;
        out.type = JsonValue::Type::Array;
        if (expect(']')) return true;
        while (p < end) {
            JsonValue val;
            if (!parse_value(val)) return false;
            out.array.push_back(std::move(val));
            skip_ws();
            if (expect(']')) return true;
            if (!expect(',')) return false;
        }
        return false;
    }

    bool parse_value(JsonValue &out) {
        skip_ws();
        const char c = peek();
        if (c == '{') return parse_object(out);
        if (c == '[') return parse_array(out);
        if (c == '"') return parse_string(out);
        if (c == 't' || c == 'f' || c == 'n') return parse_literal(out);
        if ((c >= '0' && c <= '9') || c == '-') return parse_number(out);
        return false;
    }
};

bool parse_json(const std::string &text, JsonValue *out) {
    JsonParser parser;
    parser.p = text.c_str();
    parser.end = parser.p + text.size();
    return parser.parse_value(*out) && out->type == JsonValue::Type::Object;
}

const JsonValue *obj_get(const JsonValue &obj, const char *key) {
    if (obj.type != JsonValue::Type::Object) return nullptr;
    auto it = obj.object.find(key);
    if (it == obj.object.end()) return nullptr;
    return &it->second;
}

std::string json_str(const JsonValue &obj, const char *key) {
    const JsonValue *v = obj_get(obj, key);
    if (!v || v->type != JsonValue::Type::String) return {};
    return v->str;
}

double json_num(const JsonValue &obj, const char *key, double fallback = 0.0) {
    const JsonValue *v = obj_get(obj, key);
    if (!v || v->type != JsonValue::Type::Number) return fallback;
    return v->number;
}

bool json_bool(const JsonValue &obj, const char *key) {
    const JsonValue *v = obj_get(obj, key);
    return v && v->type == JsonValue::Type::BoolTrue;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

constexpr long long kSkipTtlSeconds = 30LL * 24 * 60 * 60;
constexpr long long kJikanMinIntervalMs = 400;  // ~2.5 req/s

std::mutex &skip_mutex() {
    static std::mutex m;
    return m;
}

std::mutex &jikan_mutex() {
    static std::mutex m;
    return m;
}

std::chrono::steady_clock::time_point &jikan_last_request() {
    static std::chrono::steady_clock::time_point t{};
    return t;
}

std::string skip_cache_path() { return newpipe::app_file_path("skip_cache.txt"); }
std::string mal_cache_path() { return newpipe::app_file_path("mal_cache.txt"); }

std::string url_encode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
                                c == '~';
        if (unreserved) {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0x0F];
        }
    }
    return out;
}

// Cache lines are pipe-separated, so a pipe or line break inside a title becomes a space.
std::string sanitize_field(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '|' || c == '\r' || c == '\n') out += ' ';
        else out += c;
    }
    // Trim spaces.
    size_t a = 0;
    while (a < out.size() && out[a] == ' ') a++;
    size_t b = out.size();
    while (b > a && out[b - 1] == ' ') b--;
    return out.substr(a, b - a);
}

std::vector<std::string> read_lines(const std::string &path) {
    std::vector<std::string> lines;
    std::ifstream file(path);
    if (!file.is_open()) return lines;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

std::vector<std::string> split_pipe(const std::string &line) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t pos = line.find('|', start);
        if (pos == std::string::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

// ---------------------------------------------------------------------------
// Skip cache: mal_id|episode|op_start|op_end|ed_start|ed_end|fetched_at
// ---------------------------------------------------------------------------

struct SkipCacheEntry {
    int64_t mal_id = 0;
    int episode = 0;
    double op_start = -1.0;
    double op_end = -1.0;
    double ed_start = -1.0;
    double ed_end = -1.0;
    long long fetched_at = 0;
};

bool parse_skip_entry(const std::string &line, SkipCacheEntry *out) {
    auto parts = split_pipe(line);
    if (parts.size() < 7) return false;
    SkipCacheEntry e;
    e.mal_id = std::strtoll(parts[0].c_str(), nullptr, 10);
    e.episode = std::atoi(parts[1].c_str());
    e.op_start = std::atof(parts[2].c_str());
    e.op_end = std::atof(parts[3].c_str());
    e.ed_start = std::atof(parts[4].c_str());
    e.ed_end = std::atof(parts[5].c_str());
    e.fetched_at = std::strtoll(parts[6].c_str(), nullptr, 10);
    if (e.mal_id <= 0 || e.episode <= 0) return false;
    *out = e;
    return true;
}

std::vector<SkipCacheEntry> load_skip_cache() {
    std::vector<SkipCacheEntry> entries;
    for (const auto &line : read_lines(skip_cache_path())) {
        SkipCacheEntry e;
        if (parse_skip_entry(line, &e)) entries.push_back(e);
    }
    return entries;
}

void save_skip_cache(const std::vector<SkipCacheEntry> &entries) {
    std::ofstream file(skip_cache_path(), std::ios::trunc);
    if (!file.is_open()) {
        newpipe::log_line("skip: cannot write skip_cache.txt");
        return;
    }
    for (const auto &e : entries) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%lld|%d|%.2f|%.2f|%.2f|%.2f|%lld\n",
                      (long long)e.mal_id, e.episode, e.op_start, e.op_end, e.ed_start, e.ed_end,
                      (long long)e.fetched_at);
        file << buf;
    }
}

std::vector<anime::SkipSegment> segments_from_entry(const SkipCacheEntry &e) {
    std::vector<anime::SkipSegment> out;
    if (e.op_start >= 0.0 && e.op_end > e.op_start) {
        out.push_back({e.op_start, e.op_end, "op"});
    }
    if (e.ed_start >= 0.0 && e.ed_end > e.ed_start) {
        out.push_back({e.ed_start, e.ed_end, "ed"});
    }
    return out;
}

// ---------------------------------------------------------------------------
// MAL cache: title|year|mal_id
// ---------------------------------------------------------------------------

struct MalCacheEntry {
    std::string title;
    std::string year;
    int64_t mal_id = 0;
};

bool parse_mal_entry(const std::string &line, MalCacheEntry *out) {
    auto parts = split_pipe(line);
    if (parts.size() < 3) return false;
    MalCacheEntry e;
    e.title = parts[0];
    e.year = parts[1];
    e.mal_id = std::strtoll(parts[2].c_str(), nullptr, 10);
    if (e.title.empty()) return false;
    *out = e;
    return true;
}

std::vector<MalCacheEntry> load_mal_cache() {
    std::vector<MalCacheEntry> entries;
    for (const auto &line : read_lines(mal_cache_path())) {
        MalCacheEntry e;
        if (parse_mal_entry(line, &e)) entries.push_back(e);
    }
    return entries;
}

void save_mal_cache(const std::vector<MalCacheEntry> &entries) {
    std::ofstream file(mal_cache_path(), std::ios::trunc);
    if (!file.is_open()) {
        newpipe::log_line("skip: cannot write mal_cache.txt");
        return;
    }
    for (const auto &e : entries) {
        file << e.title << '|' << e.year << '|' << e.mal_id << '\n';
    }
}

std::string aniskip_user_agent() { return "AnixHB/1.0 (Nintendo Switch)"; }

}  // namespace

namespace anime {

void reset_skip_rate_limit() {
    std::lock_guard<std::mutex> lock(jikan_mutex());
    jikan_last_request() = std::chrono::steady_clock::time_point{};
}

int64_t resolve_mal_id(const std::string &raw_title, const std::string &raw_year,
                       const std::atomic<bool> *cancel) {
    auto canceled = [cancel]() { return cancel && cancel->load(); };
    const std::string title = sanitize_field(raw_title);
    const std::string year = sanitize_field(raw_year);
    if (title.empty()) {
        newpipe::log_line("skip: resolve mal_id skipped: empty title");
        return 0;
    }

    // Cache lookup.
    {
        std::lock_guard<std::mutex> lock(skip_mutex());
        for (const auto &e : load_mal_cache()) {
            if (e.title == title && e.year == year) {
                newpipe::logf("skip: mal cache hit title=%s year=%s mal_id=%lld",
                              title.c_str(), year.c_str(), (long long)e.mal_id);
                return e.mal_id;
            }
        }
    }

    // Jikan rate limit: at least 400 ms between requests.
    {
        std::lock_guard<std::mutex> lock(jikan_mutex());
        const auto now = std::chrono::steady_clock::now();
        const auto last = jikan_last_request();
        if (last.time_since_epoch().count() != 0) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
            if (elapsed < kJikanMinIntervalMs) {
                std::this_thread::sleep_for(std::chrono::milliseconds(kJikanMinIntervalMs - elapsed));
            }
        }
        jikan_last_request() = std::chrono::steady_clock::now();
    }
    if (canceled()) return 0;

    std::string url = "https://api.jikan.moe/v4/anime?q=" + url_encode(title) + "&limit=1";
    if (!year.empty()) url += "&year=" + url_encode(year);

    newpipe::HttpsHttpClient client;
    client.set_abort_flag(cancel);
    std::vector<newpipe::HttpHeader> headers;
    headers.emplace_back("User-Agent", aniskip_user_agent().c_str());
    headers.emplace_back("Accept", "application/json");
    newpipe::logf("skip: jikan request title=%s year=%s", title.c_str(), year.c_str());

    auto resp = client.get(url, headers);
    if (!resp.has_value()) {
        // Covers network errors and HTTP 429: leave the cache untouched, return 0.
        newpipe::logf("skip: jikan request failed title=%s", title.c_str());
        return 0;
    }

    JsonValue root;
    if (!parse_json(*resp, &root)) {
        newpipe::logf("skip: jikan parse error title=%s", title.c_str());
        return 0;
    }

    int64_t mal_id = 0;
    const JsonValue *data = obj_get(root, "data");
    if (data && data->type == JsonValue::Type::Array && !data->array.empty()) {
        const JsonValue &first = data->array.front();
        if (first.type == JsonValue::Type::Object) {
            const double id = json_num(first, "mal_id", 0.0);
            if (id > 0.0 && std::isfinite(id)) mal_id = (int64_t)(id + 0.5);
        }
    }

    // Cache both hits and "not found" (0) so the next run does not ask Jikan again.
    {
        std::lock_guard<std::mutex> lock(skip_mutex());
        auto entries = load_mal_cache();
        bool updated = false;
        for (auto &e : entries) {
            if (e.title == title && e.year == year) {
                e.mal_id = mal_id;
                updated = true;
                break;
            }
        }
        if (!updated) entries.push_back({title, year, mal_id});
        save_mal_cache(entries);
    }

    newpipe::logf("skip: jikan resolved title=%s year=%s mal_id=%lld", title.c_str(),
                  year.c_str(), (long long)mal_id);
    return mal_id;
}

std::vector<SkipSegment> fetch_skip_times(int64_t mal_id, int episode, int episode_length_seconds,
                                          const std::atomic<bool> *cancel) {
    auto canceled = [cancel]() { return cancel && cancel->load(); };
    if (canceled()) return {};
    if (mal_id <= 0 || episode <= 0) {
        newpipe::logf("skip: request skipped mal_id=%lld ep=%d", (long long)mal_id, episode);
        return {};
    }
    const int length = episode_length_seconds > 0 ? episode_length_seconds : 0;

    // Cache lookup (30 day TTL).
    {
        std::lock_guard<std::mutex> lock(skip_mutex());
        const long long now = (long long)std::time(nullptr);
        for (const auto &e : load_skip_cache()) {
            if (e.mal_id == mal_id && e.episode == episode) {
                if (now - e.fetched_at < kSkipTtlSeconds && now >= e.fetched_at) {
                    auto segs = segments_from_entry(e);
                    newpipe::logf("skip: cache hit mal_id=%lld ep=%d count=%zu",
                                  (long long)mal_id, episode, segs.size());
                    return segs;
                }
            }
        }
    }

    std::string url = "https://api.aniskip.com/v2/skip-times/" + std::to_string(mal_id) + "/" +
                      std::to_string(episode) + "?types=op&types=ed&episodeLength=" +
                      std::to_string(length);

    newpipe::HttpsHttpClient client;
    client.set_abort_flag(cancel);
    std::vector<newpipe::HttpHeader> headers;
    headers.emplace_back("User-Agent", aniskip_user_agent().c_str());
    headers.emplace_back("Accept", "application/json");
    newpipe::logf("skip: request mal_id=%lld ep=%d len=%d", (long long)mal_id, episode, length);

    auto resp = client.get(url, headers);
    if (!resp.has_value()) {
        newpipe::logf("skip: request failed mal_id=%lld ep=%d", (long long)mal_id, episode);
        return {};
    }

    JsonValue root;
    if (!parse_json(*resp, &root)) {
        newpipe::logf("skip: parse error mal_id=%lld ep=%d", (long long)mal_id, episode);
        return {};
    }

    const bool found = json_bool(root, "found");
    std::vector<SkipSegment> segments;
    if (found) {
        const JsonValue *results = obj_get(root, "results");
        if (results && results->type == JsonValue::Type::Array) {
            for (const auto &item : results->array) {
                if (item.type != JsonValue::Type::Object) continue;
                const std::string type = json_str(item, "skipType");
                if (type != "op" && type != "ed") continue;
                const JsonValue *interval = obj_get(item, "interval");
                if (!interval || interval->type != JsonValue::Type::Object) continue;
                const double start = json_num(*interval, "startTime", -1.0);
                const double end = json_num(*interval, "endTime", -1.0);
                if (!std::isfinite(start) || !std::isfinite(end)) continue;
                if (start < 0.0 || end <= start) continue;
                // Keep one segment per type (the first valid one from AniSkip).
                bool duplicate = false;
                for (const auto &s : segments) {
                    if (s.type == type) duplicate = true;
                }
                if (duplicate) continue;
                segments.push_back({start, end, type});
            }
        }
    }

    newpipe::logf("skip: result mal_id=%lld ep=%d found=%d count=%zu", (long long)mal_id, episode,
                  found ? 1 : 0, segments.size());

    // Store the result (including "nothing found") to avoid repeat requests.
    SkipCacheEntry entry;
    entry.mal_id = mal_id;
    entry.episode = episode;
    entry.op_start = entry.op_end = entry.ed_start = entry.ed_end = -1.0;
    for (const auto &s : segments) {
        if (s.type == "op") {
            entry.op_start = s.start;
            entry.op_end = s.end;
        } else if (s.type == "ed") {
            entry.ed_start = s.start;
            entry.ed_end = s.end;
        }
    }
    entry.fetched_at = (long long)std::time(nullptr);
    {
        std::lock_guard<std::mutex> lock(skip_mutex());
        auto entries = load_skip_cache();
        bool updated = false;
        for (auto &e : entries) {
            if (e.mal_id == mal_id && e.episode == episode) {
                e = entry;
                updated = true;
                break;
            }
        }
        if (!updated) entries.push_back(entry);
        save_skip_cache(entries);
    }

    return segments;
}

}  // namespace anime
