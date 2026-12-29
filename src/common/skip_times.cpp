#include "anime/skip_times.hpp"

#include "newpipe/app_paths.hpp"
#include "newpipe/http_client.hpp"
#include "newpipe/log.hpp"
#include "newpipe/settings_store.hpp"

#ifdef __SWITCH__
#include <curl/curl.h>
#endif

#include <cctype>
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

// Wait until the next lookup request is allowed. Returns false when cancelled.
bool wait_lookup_rate_limit(bool anilist_source, const std::atomic<bool> *cancel) {
    // AniList allows ~30 req/min; Jikan mirrors ~4 req/s.
    const long long min_interval_ms = anilist_source ? 2000 : kJikanMinIntervalMs;
    std::lock_guard<std::mutex> lock(jikan_mutex());
    const auto now = std::chrono::steady_clock::now();
    const auto last = jikan_last_request();
    if (last.time_since_epoch().count() != 0) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
        long long remaining = min_interval_ms - elapsed;
        while (remaining > 0) {
            if (cancel && cancel->load()) return false;
            const long long step = remaining > 100 ? 100 : remaining;
            std::this_thread::sleep_for(std::chrono::milliseconds(step));
            remaining -= step;
        }
    }
    jikan_last_request() = std::chrono::steady_clock::now();
    return !(cancel && cancel->load());
}

std::string skip_cache_path() { return newpipe::app_file_path("skip_cache.txt"); }
std::string mal_cache_path() { return newpipe::app_file_path("mal_cache.txt"); }

std::string url_encode_manual(const std::string &s) {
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

// Percent-encode a query value. On the console libcurl does the encoding, so
// Cyrillic and spaces never reach the query string as raw bytes.
std::string url_encode(const std::string &s) {
#ifdef __SWITCH__
    char *escaped = curl_easy_escape(nullptr, s.c_str(), 0);
    if (escaped) {
        std::string out(escaped);
        curl_free(escaped);
        return out;
    }
#endif
    return url_encode_manual(s);
}

// First bytes of a response body for parse-error diagnostics. Control bytes and
// line breaks are escaped so Cloudflare HTML or binary data fits on one log line.
std::string body_excerpt(const std::string &body, size_t max_bytes = 64) {
    const size_t n = body.size() < max_bytes ? body.size() : max_bytes;
    std::string out;
    out.reserve(n + 16);
    for (size_t i = 0; i < n; i++) {
        const unsigned char c = (unsigned char)body[i];
        if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c < 0x20 || c == 0x7F) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\x%02x", c);
            out += buf;
        } else {
            out += (char)c;
        }
    }
    return out;
}

// Base URL for the Jikan v4-compatible MAL lookup API (empty by default).
// Set "mal_lookup_base_url" in settings.json to use a Jikan instance
// (including a self-hosted one) without a rebuild.
std::string mal_lookup_base_url() {
    std::string url = newpipe::SettingsStore::instance().settings().mal_lookup_base_url;
    while (!url.empty() && (url.front() == ' ' || url.front() == '\t')) url.erase(url.begin());
    while (!url.empty() && (url.back() == ' ' || url.back() == '\t' || url.back() == '\r' ||
                            url.back() == '\n'))
        url.pop_back();
    while (!url.empty() && url.back() == '/') url.pop_back();
    const bool http = url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
    if (!http || url.size() <= 8) return anime::kDefaultMalLookupBaseUrl;
    return url;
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
    // Old builds cached mal_id=0 ("not found"). Ignore such lines so they do
    // not block new lookups; they are dropped on the next save.
    if (e.title.empty() || e.mal_id <= 0) return false;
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
        // Never write mal_id=0: a failed lookup must be retried next time.
        if (e.mal_id <= 0) continue;
        file << e.title << '|' << e.year << '|' << e.mal_id << '\n';
    }
}

std::string aniskip_user_agent() { return "AnixHB/1.0.1 (Nintendo Switch)"; }

}  // namespace

namespace anime {

// Jikan v4-compatible lookup API (used only when mal_lookup_source is "jikan").
// Empty by default: the user sets mal_lookup_base_url in settings.json.
const char *const kDefaultMalLookupBaseUrl = "";

namespace {

// AniList GraphQL endpoint. This is the default MAL ID lookup source.
const char *const kAniListGraphqlUrl = "https://graphql.anilist.co";
const char *const kAniListMediaQuery =
    "query ($search: String) { Media(search: $search, type: ANIME) { idMal title { romaji "
    "english native } seasonYear format episodes } }";
const char *const kAniListPageQuery =
    "query ($search: String, $year: Int) { Page(perPage: 10) { media(search: $search, type: "
    "ANIME, seasonYear: $year) { idMal title { romaji english } seasonYear format episodes } } "
    "}";

enum class MalLookupStatus { Found, NotFound, Error };

// Escape a string for a JSON string literal. UTF-8 bytes pass through as-is.
std::string json_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out += (char)c;
            }
        }
    }
    return out;
}

// Active lookup source from settings.json: "anilist" (default) or "jikan".
std::string mal_lookup_source() {
    const std::string &source = newpipe::SettingsStore::instance().settings().mal_lookup_source;
    if (source == "jikan") return source;
    return "anilist";
}

// --- AniList title helpers -------------------------------------------------

enum class AniListReply { Data, NotFound, Error };

struct AniListMedia {
    int64_t mal_id = 0;
    std::string title_romaji;
    std::string title_english;
    int season_year = 0;
    std::string format;
    int episodes = 0;
};

bool is_ascii_digit(char c) { return c >= '0' && c <= '9'; }

std::string lower_ascii(std::string s) {
    for (auto &c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

std::string trim_spaces(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n'))
        e--;
    return s.substr(b, e - b);
}

std::string ordinal_en(int n) {
    const int mod100 = n % 100;
    if (mod100 >= 11 && mod100 <= 13) return std::to_string(n) + "th";
    switch (n % 10) {
    case 1: return std::to_string(n) + "st";
    case 2: return std::to_string(n) + "nd";
    case 3: return std::to_string(n) + "rd";
    default: return std::to_string(n) + "th";
    }
}

bool ends_with_any(const std::string &s, size_t end, const std::vector<std::string> &tags) {
    for (const auto &tag : tags) {
        if (end >= tag.size() && s.compare(end - tag.size(), tag.size(), tag) == 0) return true;
    }
    return false;
}

const std::vector<std::string> &tv_tags() {
    static const std::vector<std::string> tags = {"TV", "Tv", "tv", "ТВ", "Тв", "тв"};
    return tags;
}

const std::vector<std::string> &season_tags() {
    static const std::vector<std::string> tags = {"season", "Season", "SEASON", "сезон",
                                                  "Сезон", "СЕЗОН"};
    return tags;
}

// Byte length of a season tag at `pos`, or 0 when there is no tag.
size_t season_tag_len_at(const std::string &s, size_t pos) {
    for (const auto &tag : season_tags()) {
        if (pos + tag.size() <= s.size() && s.compare(pos, tag.size(), tag) == 0) {
            return tag.size();
        }
    }
    return 0;
}

// Remove a trailing season number (“3”, “3rd”, “-”) from a base title.
void strip_trailing_season_number(std::string *s) {
    const std::string t = trim_spaces(*s);
    size_t i = t.size();
    if (i >= 2) {
        const std::string suf = lower_ascii(t.substr(i - 2, 2));
        if (suf == "st" || suf == "nd" || suf == "rd" || suf == "th") i -= 2;
    }
    const size_t digits_end = i;
    while (i > 0 && is_ascii_digit(t[i - 1])) i--;
    if (i == digits_end) {
        *s = t;
        return;
    }
    if (i > 0 && (t[i - 1] == ' ' || t[i - 1] == '\t' || t[i - 1] == '-' || t[i - 1] == '.')) {
        *s = trim_spaces(t.substr(0, i - 1));
    } else if (i == 0) {
        *s = "";
    } else {
        *s = t;
    }
}

// Split “Kuroko no Basuke TV-3” into base “Kuroko no Basuke” and season 3.
// Recognizes “TV-N”, “ТВ-N”, “Nrd Season”, “Season N”, “N Season”,
// “N сезон”, “сезон N”. Season is 0 when the title has no season suffix.
void normalize_anime_title(const std::string &raw, std::string *base_out, int *season_out) {
    const std::string t = trim_spaces(raw);
    *base_out = t;
    *season_out = 0;

    auto accept = [&](const std::string &base, int season) {
        const std::string b = trim_spaces(base);
        if (b.empty() || season <= 0 || season > 99) return false;
        *base_out = b;
        *season_out = season;
        return true;
    };

    // 1) Trailing “TV-N” / “ТВ-N” / “TV N”.
    {
        size_t i = t.size();
        while (i > 0 && is_ascii_digit(t[i - 1])) i--;
        if (i < t.size() && i > 0) {
            const int season = std::atoi(t.substr(i).c_str());
            size_t tag_end = i;
            if (tag_end > 0 &&
                (t[tag_end - 1] == '-' || t[tag_end - 1] == ' ' || t[tag_end - 1] == '\t')) {
                tag_end--;
                while (tag_end > 0 && (t[tag_end - 1] == ' ' || t[tag_end - 1] == '\t')) tag_end--;
            }
            if (ends_with_any(t, tag_end, tv_tags()) && tag_end >= 2) {
                if (accept(t.substr(0, tag_end - 2), season)) return;
            }
        }
    }

    // 2) “... Season N” / “... N Season” / “... Nrd Season” /
    //    “... сезон N” / “... N сезон”.
    for (size_t pos = t.size(); pos > 0;) {
        pos--;
        const size_t tag_len = season_tag_len_at(t, pos);
        if (tag_len == 0) continue;
        const std::string after = trim_spaces(t.substr(pos + tag_len));
        int season = 0;
        std::string base = t.substr(0, pos);
        if (!after.empty()) {
            size_t d = 0;
            while (d < after.size() && is_ascii_digit(after[d])) d++;
            if (d > 0 && trim_spaces(after.substr(d)).empty()) {
                season = std::atoi(after.c_str());
                strip_trailing_season_number(&base);
            }
        }
        if (season == 0) {
            // Number before the tag: “3 сезон” / “3rd Season”.
            size_t i = base.size();
            if (i >= 2) {
                const std::string suf = lower_ascii(base.substr(i - 2, 2));
                if (suf == "st" || suf == "nd" || suf == "rd" || suf == "th") i -= 2;
            }
            const size_t digits_end = i;
            while (i > 0 && is_ascii_digit(base[i - 1])) i--;
            if (i < digits_end) {
                season = std::atoi(base.substr(i, digits_end - i).c_str());
                base = base.substr(0, i);
            }
        }
        if (accept(base, season)) return;
    }
}

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// Common Anixart/AniList spelling difference: “Basuke” <-> “Basket”.
std::string swap_basuke_spelling(std::string s) {
    const char *pairs[][2] = {{"Basuke", "Basket"}, {"basuke", "basket"}, {"BASUKE", "BASKET"},
                              {"Basket", "Basuke"}, {"basket", "basuke"}, {"BASKET", "BASUKE"}};
    for (const auto &p : pairs) {
        if (s.find(p[0]) != std::string::npos) return replace_all(s, p[0], p[1]);
    }
    return s;
}

// True when `title` contains `number` as a standalone number (not part of 13 etc.).
bool title_has_number(const std::string &title, int number) {
    if (number <= 0) return false;
    const std::string n = std::to_string(number);
    size_t pos = 0;
    while ((pos = title.find(n, pos)) != std::string::npos) {
        const bool left_ok = (pos == 0) || !is_ascii_digit(title[pos - 1]);
        const bool right_ok =
            (pos + n.size() >= title.size()) || !is_ascii_digit(title[pos + n.size()]);
        if (left_ok && right_ok) return true;
        pos += n.size();
    }
    return false;
}

bool contains_cyrillic(const std::string &s) {
    for (size_t i = 0; i + 1 < s.size(); i++) {
        const unsigned char c = (unsigned char)s[i];
        const unsigned char n = (unsigned char)s[i + 1];
        if ((c == 0xD0 && n >= 0x80 && n <= 0xBF) || (c == 0xD1 && n >= 0x80 && n <= 0xBF)) {
            return true;
        }
    }
    return false;
}

// Pause in 100 ms steps; stops early when cancelled.
bool lookup_sleep_ms(long total_ms, const std::atomic<bool> *cancel) {
    for (long waited = 0; waited < total_ms; waited += 100) {
        if (cancel && cancel->load()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return !(cancel && cancel->load());
}

// One GraphQL POST to AniList.
// - HTTP 429 and HTTP 200 + errors “Too Many Requests” wait Retry-After, retry once.
// - Network errors, HTTP 5xx, parse errors and other GraphQL errors: retry once
//   after ~1.5 s, then give up (Error).
// - errors “Not Found” -> NotFound (move to the next search variant).
AniListReply anilist_graphql(const char *query, const std::string &variables_json,
                             const std::string &label, const std::atomic<bool> *cancel,
                             JsonValue *root_out) {
    auto canceled = [cancel]() { return cancel && cancel->load(); };
    const std::string url = kAniListGraphqlUrl;
    const std::string body =
        std::string("{\"query\":\"") + json_escape(query) + "\",\"variables\":" + variables_json + "}";

    newpipe::logf("skip: mal lookup source=anilist label=%s url=%s", label.c_str(), url.c_str());
    newpipe::logf("skip: mal lookup http begin source=anilist label=%s url=%s", label.c_str(),
                  url.c_str());

    bool retry_used = false;       // one retry for network/5xx/GraphQL errors
    bool rate_retry_used = false;  // one retry for 429 / Too Many Requests
    for (int attempt = 0; attempt < 4; attempt++) {
        if (canceled()) return AniListReply::Error;
        if (!wait_lookup_rate_limit(true, cancel)) return AniListReply::Error;

        newpipe::HttpsHttpClient client;
        client.set_abort_flag(cancel);
        std::vector<newpipe::HttpHeader> headers;
        headers.emplace_back("User-Agent", aniskip_user_agent().c_str());
        headers.emplace_back("Accept", "application/json");
        headers.emplace_back("Content-Type", "application/json");

        auto resp = client.post(url, body, headers);
        const newpipe::HttpLastInfo info = client.last_info();
        newpipe::logf(
            "skip: mal lookup http done source=anilist label=%s ok=%d len=%zu status=%ld curl=%d",
            label.c_str(), info.ok ? 1 : 0, info.received, info.http_status, info.curl_code);

        const long curl_code = info.curl_code;
        const long status = info.http_status;
        bool rate_limited = false;
        bool transient_error = false;
        long retry_after = info.retry_after;

        if (!resp.has_value()) {
            if (curl_code != 0) {
                newpipe::logf("skip: mal lookup curl error=%d (%s) label=%s source=anilist",
                              (int)curl_code, info.curl_error.c_str(), label.c_str());
                transient_error = true;
            } else if (status == 429) {
                rate_limited = true;
            } else {
                if (info.received == 0) {
                    newpipe::logf("skip: mal lookup http len=0 label=%s", label.c_str());
                }
                newpipe::logf("skip: mal lookup http status=%ld label=%s", status, label.c_str());
                // 5xx is transient; other 4xx answers are not retried.
                transient_error = status >= 500;
                if (!transient_error) return AniListReply::Error;
            }
        } else if (resp->empty()) {
            newpipe::logf("skip: mal lookup http len=0 label=%s", label.c_str());
            transient_error = true;
        } else {
            JsonValue root;
            if (!parse_json(*resp, &root)) {
                newpipe::logf(
                    "skip: mal lookup anilist parse error len=%zu body_start=%s label=%s",
                    resp->size(), body_excerpt(*resp).c_str(), label.c_str());
                transient_error = true;
            } else {
                bool rate_limit_error = false;
                bool not_found_error = false;
                bool other_error = false;
                const JsonValue *errors = obj_get(root, "errors");
                if (errors && errors->type == JsonValue::Type::Array) {
                    for (const auto &e : errors->array) {
                        if (e.type != JsonValue::Type::Object) continue;
                        const std::string msg = json_str(e, "message");
                        const std::string low = lower_ascii(msg);
                        if (low.find("too many requests") != std::string::npos ||
                            low.find("rate limit") != std::string::npos) {
                            rate_limit_error = true;
                        } else if (low.find("not found") != std::string::npos) {
                            not_found_error = true;
                            newpipe::logf("skip: mal lookup anilist not found label=%s",
                                          label.c_str());
                        } else {
                            other_error = true;
                            newpipe::logf(
                                "skip: mal lookup anilist errors message=%s label=%s",
                                msg.c_str(), label.c_str());
                        }
                    }
                }

                if (rate_limit_error) {
                    // AniList can signal the limit with HTTP 200 + errors[].
                    rate_limited = true;
                } else if (other_error) {
                    // Validation/internal errors are not a "not found" answer.
                    transient_error = true;
                } else if (not_found_error) {
                    return AniListReply::NotFound;
                } else {
                    *root_out = std::move(root);
                    return AniListReply::Data;
                }
            }
        }

        if (rate_limited) {
            long wait = retry_after;
            if (wait < 0) wait = 2;
            if (wait > 10) wait = 10;  // do not stall the worker for long
            newpipe::logf("skip: mal lookup 429 retry_after=%ld attempt=%d label=%s", wait,
                          rate_retry_used ? 2 : 1, label.c_str());
            if (!rate_retry_used) {
                rate_retry_used = true;
                if (!lookup_sleep_ms(wait * 1000, cancel)) return AniListReply::Error;
                newpipe::logf("skip: mal lookup retry label=%s", label.c_str());
                continue;
            }
            newpipe::logf("skip: mal lookup 429 gave up label=%s", label.c_str());
            return AniListReply::Error;
        }

        if (transient_error) {
            if (!retry_used) {
                retry_used = true;
                newpipe::logf(
                    "skip: mal lookup anilist retry attempt=1 label=%s curl=%ld status=%ld",
                    label.c_str(), curl_code, status);
                if (!lookup_sleep_ms(1500, cancel)) return AniListReply::Error;
                continue;
            }
            newpipe::logf("skip: mal lookup anilist give up label=%s curl=%ld status=%ld",
                          label.c_str(), curl_code, status);
            return AniListReply::Error;
        }
        return AniListReply::Error;
    }
    return AniListReply::Error;
}

bool anilist_read_media(const JsonValue &item, AniListMedia *out) {
    if (item.type != JsonValue::Type::Object) return false;
    const double id = json_num(item, "idMal", 0.0);
    if (!(id > 0.0 && std::isfinite(id))) return false;
    out->mal_id = (int64_t)(id + 0.5);
    const JsonValue *title = obj_get(item, "title");
    if (title && title->type == JsonValue::Type::Object) {
        out->title_romaji = json_str(*title, "romaji");
        out->title_english = json_str(*title, "english");
    }
    out->season_year = (int)json_num(item, "seasonYear", 0.0);
    out->format = json_str(item, "format");
    out->episodes = (int)json_num(item, "episodes", 0.0);
    return true;
}

// AniList MAL ID lookup.
// 1) Media(search=original)
// 2) Media(search=base + “Nth Season”)
// 3) Same with “Basuke” <-> “Basket” and “TV-N” -> “N Season” fixes
// 4) Page(search=base, seasonYear=year), pick a TV entry near the year.
MalLookupStatus lookup_mal_anilist(const std::string &title, const std::string &year,
                                   const std::atomic<bool> *cancel, int64_t *out_mal_id,
                                   std::string *out_search_key) {
    auto canceled = [cancel]() { return cancel && cancel->load(); };
    *out_mal_id = 0;
    if (out_search_key) out_search_key->clear();

    // Search titles, most specific first.
    std::vector<std::string> queries;
    auto add_query = [&queries](const std::string &s) {
        const std::string t = trim_spaces(s);
        if (t.empty()) return;
        for (const auto &x : queries) {
            if (x == t) return;
        }
        queries.push_back(t);
    };
    add_query(title);

    std::string base;
    int season = 0;
    normalize_anime_title(title, &base, &season);
    if (season > 0) {
        const std::string ord = ordinal_en(season);
        const std::string num = std::to_string(season);
        add_query(base + " " + ord + " Season");
        add_query(swap_basuke_spelling(base) + " " + ord + " Season");
        add_query(base + " " + num + " Season");
        add_query(swap_basuke_spelling(base) + " " + num + " Season");
    } else {
        const std::string swapped = swap_basuke_spelling(title);
        if (swapped != title) add_query(swapped);
    }
    newpipe::logf("skip: mal lookup anilist normalized base=%s season=%d queries=%zu",
                  base.c_str(), season, queries.size());

    for (size_t qi = 0; qi < queries.size(); qi++) {
        const std::string &q = queries[qi];
        if (canceled()) return MalLookupStatus::Error;
        newpipe::logf("skip: mal lookup anilist try=%zu/%zu search=%s", qi + 1, queries.size(),
                      q.c_str());
        JsonValue root;
        const std::string vars = "{\"search\":\"" + json_escape(q) + "\"}";
        const AniListReply reply = anilist_graphql(kAniListMediaQuery, vars, q, cancel, &root);
        if (canceled()) return MalLookupStatus::Error;
        // Error after the one retry: move to the next search variant.
        if (reply != AniListReply::Data) {
            if (reply == AniListReply::Error) {
                newpipe::logf("skip: mal lookup anilist next variant after error search=%s",
                              q.c_str());
            }
            continue;
        }
        const JsonValue *data = obj_get(root, "data");
        const JsonValue *media_node = data ? obj_get(*data, "Media") : nullptr;
        AniListMedia media;
        if (media_node && anilist_read_media(*media_node, &media)) {
            *out_mal_id = media.mal_id;
            if (out_search_key) *out_search_key = q;
            newpipe::logf(
                "skip: mal lookup anilist resolved mal_id=%lld title_mal=%s seasonYear=%d "
                "format=%s search=%s",
                (long long)media.mal_id, media.title_romaji.c_str(), media.season_year,
                media.format.c_str(), q.c_str());
            return MalLookupStatus::Found;
        }
    }

    // Fallback: search by base title near the season year and pick the TV entry.
    int year_num = 0;
    if (!year.empty()) year_num = std::atoi(year.c_str());
    if (!base.empty() && year_num > 0) {
        if (canceled()) return MalLookupStatus::Error;
        newpipe::logf("skip: mal lookup anilist page fallback base=%s year=%d season=%d",
                      base.c_str(), year_num, season);
        const std::string vars = "{\"search\":\"" + json_escape(base) +
                                 "\",\"year\":" + std::to_string(year_num) + "}";
        JsonValue root;
        const AniListReply reply =
            anilist_graphql(kAniListPageQuery, vars, "page:" + base, cancel, &root);
        if (canceled()) return MalLookupStatus::Error;
        // Page error after the retry: fall through (NotFound), no more variants left.
        if (reply == AniListReply::Data) {
            const JsonValue *data = obj_get(root, "data");
            const JsonValue *page = data ? obj_get(*data, "Page") : nullptr;
            const JsonValue *list = page ? obj_get(*page, "media") : nullptr;
            if (list && list->type == JsonValue::Type::Array) {
                AniListMedia best;
                bool have_best = false;
                bool best_has_season = false;
                for (const auto &item : list->array) {
                    AniListMedia m;
                    if (!anilist_read_media(item, &m)) continue;
                    const int sy = m.season_year;
                    if (std::abs(sy - year_num) > 1) continue;
                    if (m.format != "TV") continue;
                    const bool has_season_num =
                        season > 0 && (title_has_number(m.title_romaji, season) ||
                                       title_has_number(m.title_english, season));
                    // Require the season number in the title, or season 1.
                    if (season > 0 && !has_season_num && season != 1) continue;
                    newpipe::logf(
                        "skip: mal lookup anilist page candidate mal_id=%lld title_mal=%s "
                        "seasonYear=%d format=%s episodes=%d season_match=%d",
                        (long long)m.mal_id, m.title_romaji.c_str(), m.season_year,
                        m.format.c_str(), m.episodes, has_season_num ? 1 : 0);
                    bool better = false;
                    if (!have_best) {
                        better = true;
                    } else if (has_season_num != best_has_season) {
                        better = has_season_num;
                    } else if (m.episodes != best.episodes) {
                        better = m.episodes > best.episodes;
                    } else {
                        better = std::abs(sy - year_num) < std::abs(best.season_year - year_num);
                    }
                    if (better) {
                        best = m;
                        best_has_season = has_season_num;
                        have_best = true;
                    }
                }
                if (have_best) {
                    *out_mal_id = best.mal_id;
                    if (out_search_key) *out_search_key = base;
                    newpipe::logf(
                        "skip: mal lookup anilist resolved mal_id=%lld title_mal=%s "
                        "seasonYear=%d format=%s search=page:%s",
                        (long long)best.mal_id, best.title_romaji.c_str(), best.season_year,
                        best.format.c_str(), base.c_str());
                    return MalLookupStatus::Found;
                }
            }
        }
    }

    return MalLookupStatus::NotFound;
}

// Route one lookup to the selected source. Never throws.
// `out_search_key` receives the title variant that resolved (AniList only).
MalLookupStatus lookup_mal_once(const std::string &title, const std::string &year,
                                const std::atomic<bool> *cancel, int64_t *out_mal_id,
                                std::string *out_search_key);

// One Jikan v4 lookup (with one retry after HTTP 429). Never throws.
MalLookupStatus lookup_mal_jikan(const std::string &title, const std::string &year,
                                 const std::atomic<bool> *cancel, int64_t *out_mal_id) {
    auto canceled = [cancel]() { return cancel && cancel->load(); };
    *out_mal_id = 0;
    const std::string base = mal_lookup_base_url();
    if (base.empty()) {
        newpipe::log_line("skip: mal lookup jikan base url empty");
        return MalLookupStatus::Error;
    }
    std::string url = base + "/anime?q=" + url_encode(title) + "&limit=1";
    if (!year.empty()) url += "&year=" + url_encode(year);

    newpipe::logf("skip: mal lookup title=%s year=%s base=%s", title.c_str(), year.c_str(),
                  base.c_str());
    newpipe::logf("skip: mal lookup http begin title=%s url=%s", title.c_str(), url.c_str());

    for (int attempt = 0; attempt < 2; attempt++) {
        if (canceled()) return MalLookupStatus::Error;
        newpipe::HttpsHttpClient client;
        client.set_abort_flag(cancel);
        std::vector<newpipe::HttpHeader> headers;
        headers.emplace_back("User-Agent", aniskip_user_agent().c_str());
        headers.emplace_back("Accept", "application/json");

        auto resp = client.get(url, headers);
        const newpipe::HttpLastInfo info = client.last_info();
        newpipe::logf("skip: mal lookup http done title=%s ok=%d len=%zu status=%ld curl=%d",
                      title.c_str(), info.ok ? 1 : 0, info.received, info.http_status,
                      info.curl_code);

        if (!resp.has_value()) {
            if (info.curl_code != 0) {
                newpipe::logf("skip: mal lookup curl error=%d (%s) title=%s", info.curl_code,
                              info.curl_error.c_str(), title.c_str());
                return MalLookupStatus::Error;
            }
            if (info.http_status == 429) {
                long wait = info.retry_after;
                if (wait < 0) wait = 2;
                if (wait > 10) wait = 10;  // do not stall the worker for long
                newpipe::logf("skip: mal lookup 429 retry_after=%ld attempt=%d title=%s", wait,
                              attempt + 1, title.c_str());
                if (attempt == 0) {
                    // Wait in 100 ms steps so cancel stops the wait quickly.
                    for (long waited = 0; waited < wait * 1000; waited += 100) {
                        if (canceled()) return MalLookupStatus::Error;
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    newpipe::logf("skip: mal lookup retry title=%s", title.c_str());
                    continue;
                }
                newpipe::logf("skip: mal lookup 429 gave up title=%s", title.c_str());
                return MalLookupStatus::Error;
            }
            if (info.received == 0) {
                newpipe::logf("skip: mal lookup http len=0 title=%s", title.c_str());
            }
            newpipe::logf("skip: mal lookup http status=%ld title=%s", info.http_status,
                          title.c_str());
            return MalLookupStatus::Error;
        }

        if (resp->empty()) {
            newpipe::logf("skip: mal lookup http len=0 title=%s", title.c_str());
            return MalLookupStatus::Error;
        }

        JsonValue root;
        if (!parse_json(*resp, &root)) {
            newpipe::logf("skip: mal lookup parse error title=%s len=%zu body_start=%s",
                          title.c_str(), resp->size(), body_excerpt(*resp).c_str());
            return MalLookupStatus::Error;
        }

        const JsonValue *data = obj_get(root, "data");
        if (data && data->type == JsonValue::Type::Array && !data->array.empty()) {
            const JsonValue &first = data->array.front();
            if (first.type == JsonValue::Type::Object) {
                const double id = json_num(first, "mal_id", 0.0);
                if (id > 0.0 && std::isfinite(id)) {
                    *out_mal_id = (int64_t)(id + 0.5);
                    return MalLookupStatus::Found;
                }
            }
        }
        return MalLookupStatus::NotFound;
    }
    return MalLookupStatus::Error;
}

MalLookupStatus lookup_mal_once(const std::string &title, const std::string &year,
                                const std::atomic<bool> *cancel, int64_t *out_mal_id,
                                std::string *out_search_key) {
    if (out_search_key) out_search_key->clear();
    if (mal_lookup_source() == "jikan") {
        return lookup_mal_jikan(title, year, cancel, out_mal_id);
    }
    return lookup_mal_anilist(title, year, cancel, out_mal_id, out_search_key);
}

}  // namespace

void reset_skip_rate_limit() {
    std::lock_guard<std::mutex> lock(jikan_mutex());
    jikan_last_request() = std::chrono::steady_clock::time_point{};
}

int64_t resolve_mal_id(const std::string &title, const std::string &year,
                       const std::atomic<bool> *cancel) {
    return resolve_mal_id(std::vector<std::string>{title}, year, cancel);
}

int64_t resolve_mal_id(const std::vector<std::string> &titles_in_order,
                       const std::string &raw_year, const std::atomic<bool> *cancel,
                       int64_t release_id) {
    auto canceled = [cancel]() { return cancel && cancel->load(); };
    const std::string year = sanitize_field(raw_year);

    // Clean up the candidate list: drop empty titles and duplicates.
    std::vector<std::string> titles;
    for (const auto &raw : titles_in_order) {
        const std::string t = sanitize_field(raw);
        if (t.empty()) continue;
        bool dup = false;
        for (const auto &seen : titles) {
            if (seen == t) {
                dup = true;
                break;
            }
        }
        if (!dup) titles.push_back(t);
    }
    const std::string source = mal_lookup_source();
    std::string display_title;
    for (const auto &raw : titles_in_order) {
        const std::string t = sanitize_field(raw);
        if (!t.empty()) {
            display_title = t;
            break;
        }
    }
    if (titles.empty()) {
        if (source == "anilist") {
            newpipe::logf("skip: mal lookup no candidates for anilist release_id=%lld title=%s",
                          (long long)release_id, display_title.c_str());
        } else {
            newpipe::log_line("skip: mal lookup skipped: empty title");
        }
        return 0;
    }

    // AniList does not know Russian titles well: filter them out up front.
    if (source == "anilist") {
        std::vector<std::string> usable;
        for (const auto &t : titles) {
            if (contains_cyrillic(t)) {
                newpipe::logf("skip: mal lookup skip cyrillic title=%s", t.c_str());
                continue;
            }
            usable.push_back(t);
        }
        titles = std::move(usable);
        if (titles.empty()) {
            newpipe::logf("skip: mal lookup no candidates for anilist release_id=%lld title=%s",
                          (long long)release_id, display_title.c_str());
            return 0;
        }
    }

    newpipe::logf("skip: mal lookup provider=%s candidates=%zu year=%s", source.c_str(),
                  titles.size(), year.c_str());

    for (size_t i = 0; i < titles.size(); i++) {
        if (canceled()) return 0;
        const std::string &title = titles[i];

        // Cache lookup: exact input title first, then seasonal search variants
        // (they always contain the season number). A bare base title without a
        // season is never used as a cache key: it can point at a wrong season.
        std::string base_title;
        int base_season = 0;
        normalize_anime_title(title, &base_title, &base_season);
        {
            std::lock_guard<std::mutex> lock(skip_mutex());
            const auto cache = load_mal_cache();
            auto try_key = [&](const std::string &key, int season) -> int64_t {
                for (const auto &e : cache) {
                    if (e.year != year || e.mal_id <= 0 || e.title != key) continue;
                    newpipe::logf("skip: mal cache hit key=%s season=%d year=%s mal_id=%lld",
                                  key.c_str(), season, year.c_str(), (long long)e.mal_id);
                    return e.mal_id;
                }
                return 0;
            };
            const int64_t hit_title = try_key(title, base_season);
            if (hit_title > 0) return hit_title;
            if (base_season > 0 && !base_title.empty()) {
                const std::string ord = ordinal_en(base_season);
                const std::string num = std::to_string(base_season);
                const std::vector<std::string> seasonal_keys = {
                    base_title + " " + ord + " Season",
                    swap_basuke_spelling(base_title) + " " + ord + " Season",
                    base_title + " " + num + " Season",
                    swap_basuke_spelling(base_title) + " " + num + " Season",
                };
                for (const auto &k : seasonal_keys) {
                    if (k == title) continue;
                    const int64_t hit = try_key(k, base_season);
                    if (hit > 0) return hit;
                }
            }
        }

        // Jikan rate limit (~4 req/s). AniList requests are limited inside
        // anilist_graphql (per request, including retries).
        if (source == "jikan") {
            if (!wait_lookup_rate_limit(false, cancel)) return 0;
        }
        if (canceled()) return 0;

        int64_t mal_id = 0;
        std::string search_key;
        newpipe::logf("skip: mal lookup candidate=%zu/%zu title=%s", i + 1, titles.size(),
                      title.c_str());
        const MalLookupStatus status =
            lookup_mal_once(title, year, cancel, &mal_id, &search_key);
        if (canceled()) return 0;

        if (status == MalLookupStatus::Found && mal_id > 0) {
            // Cache hits only (mal_id=0 is never written). Store the input title
            // and the resolved search variant only when it carries a season number.
            // A bare base title is never stored: it would match another season.
            std::vector<std::string> keys;
            auto add_key = [&keys](const std::string &k) {
                const std::string t = sanitize_field(k);
                if (t.empty()) return;
                for (const auto &x : keys) {
                    if (x == t) return;
                }
                keys.push_back(t);
            };
            add_key(title);
            if (!search_key.empty()) {
                std::string sk_base;
                int sk_season = 0;
                normalize_anime_title(search_key, &sk_base, &sk_season);
                if (sk_season > 0) add_key(search_key);
            }
            {
                std::lock_guard<std::mutex> lock(skip_mutex());
                auto entries = load_mal_cache();
                for (const auto &key : keys) {
                    bool updated = false;
                    for (auto &e : entries) {
                        if (e.title == key && e.year == year) {
                            e.mal_id = mal_id;
                            updated = true;
                            break;
                        }
                    }
                    if (!updated) entries.push_back({key, year, mal_id});
                }
                save_mal_cache(entries);
            }
            newpipe::logf("skip: mal lookup resolved mal_id=%lld title=%s year=%s",
                          (long long)mal_id, title.c_str(), year.c_str());
            return mal_id;
        }

        if (status == MalLookupStatus::NotFound) {
            newpipe::logf("skip: mal lookup not found title=%s year=%s", title.c_str(),
                          year.c_str());
            continue;  // try the next title (original -> English -> Russian)
        }

        // Error (network/HTTP/parse). For AniList the request was already retried
        // once, so try the next title candidate instead of giving up at once.
        if (source == "anilist") {
            newpipe::logf("skip: mal lookup candidate error, next title title=%s", title.c_str());
            continue;
        }
        return 0;
    }

    newpipe::logf("skip: mal lookup failed all candidates count=%zu year=%s", titles.size(),
                  year.c_str());
    return 0;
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
                    // Old builds cached empty results; ignore them so a retry with a
                    // different episode length is possible.
                    if (segs.empty()) continue;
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
    newpipe::logf("skip: aniskip http begin url=%s", url.c_str());

    // The console DNS often fails on the first try (curl error 6) and works a
    // second later, so retry transient network errors twice before giving up.
    std::optional<std::string> resp;
    newpipe::HttpLastInfo info;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (canceled()) return {};
        resp = client.get(url, headers);
        info = client.last_info();
        newpipe::logf("skip: aniskip http done ok=%d len=%zu status=%ld curl=%d attempt=%d",
                      info.ok ? 1 : 0, info.received, info.http_status, info.curl_code,
                      attempt + 1);
        if (resp.has_value()) break;
        const bool transient = info.curl_code != 0 || info.http_status <= 0 ||
                               info.http_status >= 500;
        if (!transient) break;
        if (attempt < 2) {
            const long delay_ms = attempt == 0 ? 600 : 1200;
            newpipe::logf("skip: aniskip retry wait_ms=%ld curl=%d status=%ld mal_id=%lld ep=%d",
                          delay_ms, info.curl_code, info.http_status, (long long)mal_id,
                          episode);
            if (!lookup_sleep_ms(delay_ms, cancel)) return {};
            continue;
        }
        break;
    }
    if (!resp.has_value()) {
        if (info.curl_code != 0) {
            newpipe::logf("skip: request curl error=%d (%s) mal_id=%lld ep=%d", info.curl_code,
                          info.curl_error.c_str(), (long long)mal_id, episode);
        } else {
            newpipe::logf("skip: request http status=%ld len=%zu mal_id=%lld ep=%d",
                          info.http_status, info.received, (long long)mal_id, episode);
        }
        return {};
    }

    JsonValue root;
    if (!parse_json(*resp, &root)) {
        newpipe::logf("skip: parse error mal_id=%lld ep=%d len=%zu body_start=%s",
                      (long long)mal_id, episode, resp->size(), body_excerpt(*resp).c_str());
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

    // Store only non-empty results: an empty answer may mean a wrong episode
    // length, and a retry with the mpv duration must still be possible.
    if (!segments.empty()) {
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
    }

    return segments;
}

}  // namespace anime
