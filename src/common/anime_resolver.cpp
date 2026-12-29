#include "anime/anime_resolver.hpp"

#include "anime/skip_times.hpp"
#include "newpipe/http_client.hpp"
#include "newpipe/log.hpp"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

// ============================================================================
// Minimal JSON parser (subset, no exceptions, C++17)
// ============================================================================

namespace {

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

    bool parse_value(JsonValue &out);
    bool parse_object(JsonValue &out);
    bool parse_array(JsonValue &out);
    bool parse_string(JsonValue &out);
    bool parse_number(JsonValue &out);
    bool parse_literal(JsonValue &out);
    void skip_ws();
    char peek() { return (p < end) ? *p : '\0'; }
    char next() { return (p < end) ? *p++ : '\0'; }
    bool expect(char c) {
        skip_ws();
        if (peek() == c) { next(); return true; }
        return false;
    }
};

void JsonParser::skip_ws() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
}

bool JsonParser::parse_string(JsonValue &out) {
    skip_ws();
    if (peek() != '"') return false;
    next();
    std::string s;
    while (p < end) {
        char c = next();
        if (c == '"') { out.type = JsonValue::Type::String; out.str = std::move(s); return true; }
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
                case 'u':
                    for (int i = 0; i < 4 && p < end; i++) s += next();
                    break;
                default: s += esc; break;
            }
        } else {
            s += c;
        }
    }
    return false;
}

bool JsonParser::parse_number(JsonValue &out) {
    skip_ws();
    const char *start = p;
    if (peek() == '-') p++;
    while (p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' ||
                       *p == '+' || *p == '-')) p++;
    if (p == start) return false;
    out.type = JsonValue::Type::Number;
    out.number = std::strtod(start, nullptr);
    return true;
}

bool JsonParser::parse_literal(JsonValue &out) {
    skip_ws();
    if (p + 4 <= end && strncmp(p, "true", 4) == 0) { p += 4; out.type = JsonValue::Type::BoolTrue; return true; }
    if (p + 5 <= end && strncmp(p, "false", 5) == 0) { p += 5; out.type = JsonValue::Type::BoolFalse; return true; }
    if (p + 4 <= end && strncmp(p, "null", 4) == 0) { p += 4; out.type = JsonValue::Type::Null; return true; }
    return false;
}

bool JsonParser::parse_object(JsonValue &out) {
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

bool JsonParser::parse_array(JsonValue &out) {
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

bool JsonParser::parse_value(JsonValue &out) {
    skip_ws();
    char c = peek();
    if (c == '{') return parse_object(out);
    if (c == '[') return parse_array(out);
    if (c == '"') return parse_string(out);
    if (c == 't' || c == 'f' || c == 'n') return parse_literal(out);
    if ((c >= '0' && c <= '9') || c == '-') return parse_number(out);
    return false;
}

static std::string jv_string(const JsonValue *val) {
    if (!val || val->type != JsonValue::Type::String) return {};
    return val->str;
}

static bool jv_is_object(const JsonValue *val) {
    return val && val->type == JsonValue::Type::Object;
}

static const JsonValue *obj_get(const JsonValue *obj, const char *key) {
    if (!obj || obj->type != JsonValue::Type::Object) return nullptr;
    auto it = obj->object.find(key);
    if (it == obj->object.end()) return nullptr;
    return &it->second;
}

static bool parse_json(const std::string &text, JsonValue *out) {
    JsonParser parser;
    parser.p = text.c_str();
    parser.end = parser.p + text.size();
    return parser.parse_value(*out);
}

}  // namespace

// ============================================================================
// URL helpers (ported from anixhblegacy parser.cpp)
// ============================================================================

static bool starts_with(const std::string &s, const char *prefix) {
    return s.compare(0, strlen(prefix), prefix) == 0;
}

static std::string trim(const std::string &s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

static bool resolve_url(const std::string &value, const std::string *base, std::string *out) {
    std::string v = trim(value);
    if (v.empty()) return false;

    if (starts_with(v, "http://") || starts_with(v, "https://")) {
        *out = v;
        return true;
    }

    if (starts_with(v, "//")) {
        if (base && (starts_with(*base, "http://") || starts_with(*base, "https://"))) {
            size_t p = base->find("://");
            if (p != std::string::npos) {
                *out = base->substr(0, p + 3) + v.substr(2);
                return true;
            }
        }
        return false;
    }

    if (starts_with(v, "/")) {
        if (base && (starts_with(*base, "http://") || starts_with(*base, "https://"))) {
            size_t p = base->find("://");
            if (p != std::string::npos) {
                size_t host_start = p + 3;
                size_t host_end = base->find('/', host_start);
                if (host_end == std::string::npos) host_end = base->size();
                *out = base->substr(0, host_end) + v;
                return true;
            }
        }
        return false;
    }

    if (base && (starts_with(*base, "http://") || starts_with(*base, "https://"))) {
        size_t p = base->find("://");
        if (p != std::string::npos) {
            size_t host_start = p + 3;
            size_t host_end = base->find('/', host_start);
            size_t path_start = (host_end == std::string::npos) ? base->size() : host_end;
            std::string base_path = base->substr(path_start);
            size_t last_slash = base_path.find_last_of('/');
            if (last_slash != std::string::npos) {
                base_path = base_path.substr(0, last_slash + 1);
            } else {
                base_path += "/";
            }
            size_t host_end2 = (host_end == std::string::npos) ? base->size() : host_end;
            *out = base->substr(0, host_end2) + base_path + v;
            return true;
        }
    }

    *out = v;
    return true;
}

// --- base64 decode (for Kodik atob equivalent) ---

static int base64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static std::string base64_decode(const std::string &encoded) {
    std::string ret;
    int i = 0;
    unsigned char char_array_4[4], char_array_3[3];
    for (size_t ci = 0; ci < encoded.size(); ci++) {
        char c = encoded[ci];
        if (c == '=') break;
        int v = base64_val(c);
        if (v < 0) continue;
        char_array_4[i++] = (unsigned char)v;
        if (i == 4) {
            char_array_3[0] = (char_array_4[0] << 2) + ((char_array_4[1] & 0x30) >> 4);
            char_array_3[1] = ((char_array_4[1] & 0x0f) << 4) + ((char_array_4[2] & 0x3c) >> 2);
            char_array_3[2] = ((char_array_4[2] & 0x03) << 6) + char_array_4[3];
            for (i = 0; i < 3; i++) ret += char_array_3[i];
            i = 0;
        }
    }
    if (i) {
        for (int j = i; j < 4; j++) char_array_4[j] = 0;
        char_array_3[0] = (char_array_4[0] << 2) + ((char_array_4[1] & 0x30) >> 4);
        char_array_3[1] = ((char_array_4[1] & 0x0f) << 4) + ((char_array_4[2] & 0x3c) >> 2);
        char_array_3[2] = ((char_array_4[2] & 0x03) << 6) + char_array_4[3];
        for (int j = 0; j < i - 1; j++) ret += char_array_3[j];
    }
    return ret;
}

// --- HTML entity decode (for OK data-options) ---

static std::string html_entity_decode(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '&' && i + 1 < s.size()) {
            size_t end = s.find(';', i);
            if (end != std::string::npos && end - i <= 10) {
                std::string entity = s.substr(i + 1, end - i - 1);
                if (entity == "quot") { out += '"'; i = end; continue; }
                if (entity == "apos") { out += '\''; i = end; continue; }
                if (entity == "amp") { out += '&'; i = end; continue; }
                if (entity == "lt") { out += '<'; i = end; continue; }
                if (entity == "gt") { out += '>'; i = end; continue; }
                if (entity.compare(0, 2, "#x") == 0 || entity.compare(0, 2, "#X") == 0) {
                    unsigned long cp = std::strtoul(entity.substr(2).c_str(), nullptr, 16);
                    if (cp > 0 && cp <= 0x10FFFF) {
                        if (cp < 0x80) { out += (char)cp; }
                        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        i = end; continue;
                    }
                } else if (entity[0] == '#') {
                    unsigned long cp = std::strtoul(entity.substr(1).c_str(), nullptr, 10);
                    if (cp > 0 && cp <= 0x10FFFF) {
                        if (cp < 0x80) { out += (char)cp; }
                        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                        i = end; continue;
                    }
                }
            }
        }
        out += s[i];
    }
    return out;
}

// --- Find word.hash = 'value' or word.hash="value" ---

static bool extract_quoted_value(const std::string &html, const char *prop_name, std::string &out) {
    size_t prop_len = strlen(prop_name);
    size_t pos = 0;
    while ((pos = html.find(prop_name, pos)) != std::string::npos) {
        if (pos == 0 || html[pos - 1] != '.') { pos++; continue; }
        if (pos > 1 && !isalnum((unsigned char)html[pos - 2]) && html[pos - 2] != '_') { pos++; continue; }
        size_t after = pos + prop_len;
        while (after < html.size() && (html[after] == ' ' || html[after] == '\t')) after++;
        if (after >= html.size() || html[after] != '=') { pos++; continue; }
        after++;
        while (after < html.size() && (html[after] == ' ' || html[after] == '\t')) after++;
        if (after >= html.size()) { pos++; continue; }
        char quote = html[after];
        if (quote != '"' && quote != '\'') { pos++; continue; }
        after++;
        size_t val_start = after;
        size_t val_end = html.find(quote, val_start);
        if (val_end == std::string::npos) { pos++; continue; }
        out = html.substr(val_start, val_end - val_start);
        return true;
    }
    return false;
}

static std::string generate_uuid_v4() {
    static const char *chars = "0123456789abcdef";
    std::string uuid(36, '-');
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) continue;
        int r = rand() % 16;
        if (i == 12) r = 4;
        if (i == 16) r = (r & 0x3) | 0x8;
        uuid[i] = chars[r];
    }
    return uuid;
}

// --- HLS master parsing ---

static std::string hls_resolve_relative(const std::string &url, const std::string &base) {
    std::string resolved;
    if (resolve_url(url, &base, &resolved)) return resolved;
    return url;
}

struct IVideoSource {
    std::string src;
    std::string type;
    std::vector<newpipe::HttpHeader> headers;
};

using VideoLinks = std::map<std::string, std::vector<IVideoSource>>;

static VideoLinks parse_hls_master(const std::string &content, const std::string &playlist_url,
                                   const std::vector<newpipe::HttpHeader> &headers) {
    VideoLinks links;
    std::string trimmed = content;
    if (trimmed.size() >= 3 && (unsigned char)trimmed[0] == 0xEF &&
        (unsigned char)trimmed[1] == 0xBB && (unsigned char)trimmed[2] == 0xBF) {
        trimmed = trimmed.substr(3);
    }

    std::string base_url = playlist_url;

    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < trimmed.size()) {
        size_t eol = trimmed.find_first_of("\r\n", pos);
        if (eol == std::string::npos) eol = trimmed.size();
        lines.push_back(trimmed.substr(pos, eol - pos));
        if (eol < trimmed.size() && trimmed[eol] == '\r' && eol + 1 < trimmed.size() && trimmed[eol + 1] == '\n') eol++;
        pos = eol + 1;
    }

    if (lines.empty() || lines[0] != "#EXTM3U") {
        return links;
    }

    std::string pending_quality = "unknown";
    bool pending_valid = false;

    for (size_t i = 1; i < lines.size(); i++) {
        std::string line = lines[i];
        size_t a = 0;
        while (a < line.size() && (line[a] == ' ' || line[a] == '\t')) a++;
        size_t b = line.size();
        while (b > a && (line[b - 1] == ' ' || line[b - 1] == '\t')) b--;
        line = line.substr(a, b - a);

        if (line.empty()) continue;

        if (line.compare(0, 19, "#EXT-X-STREAM-INF:") == 0) {
            pending_quality = "unknown";
            pending_valid = true;

            std::string attrs = line.substr(19);
            size_t ai = 0;
            while (ai < attrs.size()) {
                if (attrs[ai] == ',') { ai++; continue; }
                size_t name_start = ai;
                while (ai < attrs.size() && attrs[ai] != '=' && attrs[ai] != ',') ai++;
                std::string name = attrs.substr(name_start, ai - name_start);
                if (ai >= attrs.size() || attrs[ai] != '=') break;
                ai++;
                std::string value;
                if (ai < attrs.size() && attrs[ai] == '"') {
                    ai++;
                    size_t val_start = ai;
                    while (ai < attrs.size() && attrs[ai] != '"') ai++;
                    value = attrs.substr(val_start, ai - val_start);
                    if (ai < attrs.size()) ai++;
                } else {
                    size_t val_start = ai;
                    while (ai < attrs.size() && attrs[ai] != ',') ai++;
                    value = attrs.substr(val_start, ai - val_start);
                }

                if (name == "RESOLUTION") {
                    size_t xpos = value.find('x');
                    if (xpos != std::string::npos) {
                        std::string height_str = value.substr(xpos + 1);
                        int height = std::atoi(height_str.c_str());
                        if (height > 0) {
                            pending_quality = std::to_string(height);
                            pending_valid = true;
                        }
                    }
                }
            }
            continue;
        }

        if (line.compare(0, 3, "#EXT") == 0) {
            pending_valid = false;
            continue;
        }

        if (line[0] == '#') continue;
        if (!pending_valid) continue;

        std::string resolved = hls_resolve_relative(line, base_url);
        if (!(starts_with(resolved, "http://") || starts_with(resolved, "https://"))) continue;

        IVideoSource src;
        src.src = resolved;
        src.type = "application/vnd.apple.mpegurl";
        src.headers = headers;

        auto &vec = links[pending_quality];
        bool dup = false;
        for (const auto &s : vec) {
            if (s.src == src.src) { dup = true; break; }
        }
        if (!dup) vec.push_back(src);

        pending_valid = false;
    }

    if (links.empty() &&
        (content.find("#EXTINF") != std::string::npos ||
         content.find("#EXT-X-TARGETDURATION") != std::string::npos)) {
        IVideoSource src;
        src.src = playlist_url;
        src.type = "application/vnd.apple.mpegurl";
        src.headers = headers;
        links["unknown"].push_back(src);
    }

    return links;
}

// ============================================================================
// Per-site parsers (ported from anixhblegacy parser.cpp)
// ============================================================================

// ----- AniLibria (aniliberty.top) -----

static const char *kAniLibriaDomain = "aniliberty.top";
static const char *kAniLibriaEndpoint = "/api/v1/anime/releases";

static VideoLinks anilibria_get_direct_links(const std::string &link) {
    VideoLinks empty;

    std::string id_str, ep_str;
    size_t qpos = link.find('?');
    if (qpos != std::string::npos) {
        std::string query = link.substr(qpos + 1);
        size_t pi = 0;
        while (pi < query.size()) {
            size_t eq = query.find('=', pi);
            size_t amp = query.find('&', pi);
            if (eq == std::string::npos) break;
            size_t val_start = eq + 1;
            size_t val_end = (amp == std::string::npos) ? query.size() : amp;
            std::string key = query.substr(pi, eq - pi);
            std::string val = query.substr(val_start, val_end - val_start);
            if (key == "id") id_str = val;
            if (key == "ep") ep_str = val;
            pi = val_end + 1;
        }
    }

    if (id_str.empty()) return empty;
    for (char c : id_str) if (!isdigit((unsigned char)c)) return empty;

    if (ep_str.empty()) return empty;
    for (char c : ep_str) if (!isdigit((unsigned char)c)) return empty;
    int episode_number = std::atoi(ep_str.c_str());
    if (episode_number < 1) return empty;

    std::string endpoint = std::string("https://") + kAniLibriaDomain + kAniLibriaEndpoint + "/" + id_str;

    newpipe::HttpsHttpClient client;
    std::vector<newpipe::HttpHeader> headers;
    std::optional<std::string> resp = client.get(endpoint, headers);
    if (!resp.has_value()) return empty;

    JsonValue root;
    if (!parse_json(*resp, &root) || root.type != JsonValue::Type::Object) {
        return empty;
    }

    const JsonValue *episodes_arr = obj_get(&root, "episodes");
    if (!episodes_arr || episodes_arr->type != JsonValue::Type::Array) {
        return empty;
    }

    const JsonValue *target = nullptr;
    for (const auto &entry : episodes_arr->array) {
        if (!jv_is_object(&entry)) continue;
        const JsonValue *ordinal = obj_get(&entry, "ordinal");
        if (ordinal && ordinal->type == JsonValue::Type::Number &&
            (long long)ordinal->number == episode_number) {
            target = &entry;
            break;
        }
    }

    if (!target) return empty;

    VideoLinks links;
    const char *qualities[3] = { "1080", "720", "480" };
    for (int q = 0; q < 3; q++) {
        std::string field = "hls_" + std::string(qualities[q]);
        std::string source = jv_string(obj_get(target, field.c_str()));
        if (source.empty()) continue;

        std::string resolved;
        if (!resolve_url(source, &endpoint, &resolved)) continue;

        IVideoSource src;
        src.src = resolved;
        src.type = "application/vnd.apple.mpegurl";
        links[qualities[q]].push_back(src);
    }

    return links;
}

// ----- Kodik (kodikplayer.com) -----

static const char *kKodikDomain = "kodikplayer.com";
static const char *kKodikEndpoint = "/ftor";

// Parse "0:30" / "1:02:03" / "90" into seconds.
static bool kodik_parse_timecode(const std::string &raw, double *out) {
    const std::string s = trim(raw);
    if (s.empty()) return false;
    double total = 0.0;
    int parts = 0;
    size_t start = 0;
    while (start <= s.size()) {
        size_t colon = s.find(':', start);
        std::string part = s.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
        part = trim(part);
        if (part.empty()) return false;
        char *endp = nullptr;
        const double v = std::strtod(part.c_str(), &endp);
        if (endp == part.c_str() || *endp != '\0' || v < 0.0 || !std::isfinite(v)) return false;
        total = total * 60.0 + v;
        parts++;
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    if (parts == 0) return false;
    *out = total;
    return true;
}

// First valid pair is "op", the second is "ed" (Kodik order).
static void kodik_add_skip_pair(std::vector<anime::SkipSegment> *out, double start, double end) {
    if (!out || end <= start) return;
    if (out->empty()) {
        out->push_back({start, end, "op"});
    } else if (out->size() == 1) {
        out->push_back({start, end, "ed"});
    }
}

// Parse Kodik's parseSkipButton argument: "0:30-1:50,22:55-24:05".
static std::vector<anime::SkipSegment> kodik_parse_skip_string(const std::string &list) {
    std::vector<anime::SkipSegment> out;
    size_t pos = 0;
    while (pos <= list.size()) {
        size_t comma = list.find(',', pos);
        std::string chunk = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        size_t dash = chunk.find('-');
        if (dash != std::string::npos) {
            double start = 0.0, end = 0.0;
            if (kodik_parse_timecode(chunk.substr(0, dash), &start) &&
                kodik_parse_timecode(chunk.substr(dash + 1), &end)) {
                kodik_add_skip_pair(&out, start, end);
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

// Extract Kodik timecodes from the player page or endpoint response.
// Supports both playerSettings.skipButton = parseSkipButton("...", ...)
// and a JSON array such as [[0,90],[1350,1440]].
static std::vector<anime::SkipSegment> kodik_extract_skip(const std::string &text) {
    std::vector<anime::SkipSegment> out;

    size_t pos = text.find("parseSkipButton");
    if (pos != std::string::npos) {
        size_t open = text.find('(', pos);
        if (open != std::string::npos) {
            size_t p = open + 1;
            while (p < text.size() && isspace((unsigned char)text[p])) p++;
            if (p < text.size() && (text[p] == '"' || text[p] == '\'')) {
                const char quote = text[p++];
                size_t end = text.find(quote, p);
                if (end != std::string::npos) {
                    out = kodik_parse_skip_string(text.substr(p, end - p));
                    if (!out.empty()) return out;
                }
            }
        }
    }

    // Fallback: JSON array right after a skipButton-style key.
    pos = text.find("skipButton");
    if (pos == std::string::npos) return out;
    size_t lb = text.find('[', pos);
    if (lb == std::string::npos || lb - pos > 64) return out;
    int depth = 0;
    size_t rb = std::string::npos;
    for (size_t i = lb; i < text.size(); i++) {
        if (text[i] == '[') depth++;
        else if (text[i] == ']') {
            depth--;
            if (depth == 0) { rb = i; break; }
        }
    }
    if (rb == std::string::npos) return out;
    JsonValue root;
    if (!parse_json(text.substr(lb, rb - lb + 1), &root) || root.type != JsonValue::Type::Array) {
        return out;
    }
    for (const auto &entry : root.array) {
        if (entry.type != JsonValue::Type::Array || entry.array.size() < 2) continue;
        double start = 0.0, end = 0.0;
        auto read_val = [](const JsonValue &v, double *dst) {
            if (v.type == JsonValue::Type::Number) {
                *dst = v.number;
                return true;
            }
            if (v.type == JsonValue::Type::String) return kodik_parse_timecode(v.str, dst);
            return false;
        };
        if (read_val(entry.array[0], &start) && read_val(entry.array[1], &end)) {
            kodik_add_skip_pair(&out, start, end);
        }
    }
    return out;
}

static std::string kodik_skip_number(double value) {
    char buf[32];
    if (std::fabs(value - std::round(value)) < 0.005) {
        std::snprintf(buf, sizeof(buf), "%.0f", value);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", value);
    }
    return buf;
}

static std::string kodik_skip_ranges(const std::vector<anime::SkipSegment> &segments,
                                     const char *type) {
    std::string out;
    for (const auto &seg : segments) {
        if (seg.type != type) continue;
        if (!out.empty()) out += ",";
        out += kodik_skip_number(seg.start) + "," + kodik_skip_number(seg.end);
    }
    return "[" + out + "]";
}

static void kodik_log_skip(const std::vector<anime::SkipSegment> &segments) {
    if (segments.empty()) {
        newpipe::log_line("skip: kodik timecodes empty");
        return;
    }
    newpipe::logf("skip: kodik timecodes found count=%zu op=%s ed=%s", segments.size(),
                  kodik_skip_ranges(segments, "op").c_str(),
                  kodik_skip_ranges(segments, "ed").c_str());
}

static std::string kodik_obfuscate_decode(const std::string &encoded) {
    std::string shifted;
    shifted.reserve(encoded.size());
    for (char c : encoded) {
        if (c >= 'A' && c <= 'Z') {
            shifted += (char)(((c - 'A' + 18) % 26) + 'A');
        } else if (c >= 'a' && c <= 'z') {
            shifted += (char)(((c - 'a' + 18) % 26) + 'a');
        } else {
            shifted += c;
        }
    }
    return base64_decode(shifted);
}

static VideoLinks kodik_get_direct_links(const std::string &link, std::string endpoint_path,
                                         std::vector<anime::SkipSegment> *out_skip = nullptr) {
    VideoLinks empty;

    std::string endpoint_str;
    if (!endpoint_path.empty()) {
        std::string base = std::string("https://") + kKodikDomain;
        if (!resolve_url(endpoint_path, &base, &endpoint_str)) return empty;
    } else {
        endpoint_str = std::string("https://") + kKodikDomain + kKodikEndpoint;
    }

    std::string expected_prefix = std::string("https://") + kKodikDomain;
    if (endpoint_str.compare(0, expected_prefix.size(), expected_prefix) != 0) return empty;

    newpipe::HttpsHttpClient client;
    std::vector<newpipe::HttpHeader> headers;
    std::optional<std::string> page = client.get(link, headers);
    if (!page.has_value()) {
        printf("[KODIK] page fetch failed for: %s\n", link.c_str());
        return empty;
    }

    const std::string &html = *page;

    std::vector<anime::SkipSegment> skip_segments = kodik_extract_skip(html);
    kodik_log_skip(skip_segments);
    if (out_skip && !skip_segments.empty()) *out_skip = skip_segments;

    std::string hash, id_val, type_val;

    extract_quoted_value(html, "hash", hash);
    extract_quoted_value(html, "id", id_val);
    extract_quoted_value(html, "type", type_val);

    printf("[KODIK] hash='%s' id='%s' type='%s'\n", hash.c_str(), id_val.c_str(), type_val.c_str());

    if (hash.empty() || id_val.empty() || type_val.empty()) return empty;

    size_t upos = html.find("var urlParams = '");
    std::string raw_params;
    if (upos != std::string::npos) {
        upos += 16;
        size_t pend = html.find("';", upos);
        if (pend != std::string::npos) raw_params = html.substr(upos, pend - upos);
    }

    std::map<std::string, std::string> params;
    if (!raw_params.empty()) {
        JsonValue root;
        if (parse_json(raw_params, &root) && jv_is_object(&root)) {
            for (const auto &kv : root.object) {
                const JsonValue &val = kv.second;
                if (val.type == JsonValue::Type::String) {
                    params[kv.first] = val.str;
                } else if (val.type == JsonValue::Type::Number) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "%g", val.number);
                    params[kv.first] = buf;
                } else if (val.type == JsonValue::Type::BoolTrue) {
                    params[kv.first] = "true";
                } else if (val.type == JsonValue::Type::BoolFalse) {
                    params[kv.first] = "false";
                }
            }
        }
    }

    std::string full_url = endpoint_str;
    bool first = full_url.find('?') == std::string::npos;
    for (const auto &kv : params) {
        if (kv.second.empty()) continue;
        full_url += (first ? "?" : "&");
        full_url += kv.first;
        full_url += "=";
        full_url += kv.second;
        first = false;
    }
    full_url += (first ? "?" : "&");
    full_url += "type=";
    full_url += type_val;
    full_url += "&hash=";
    full_url += hash;
    full_url += "&id=";
    full_url += id_val;

    std::vector<newpipe::HttpHeader> req_headers;
    req_headers.emplace_back("Referer", "");
    req_headers.emplace_back("Referer-Policy", "no-referrer");
    printf("[KODIK] requesting endpoint: %s\n", full_url.c_str());
    std::optional<std::string> resp = client.get(full_url, req_headers);
    if (!resp.has_value()) {
        printf("[KODIK] endpoint request failed\n");
        return empty;
    }
    printf("[KODIK] endpoint response, size=%zu\n", resp->size());

    if (skip_segments.empty()) {
        skip_segments = kodik_extract_skip(*resp);
        if (!skip_segments.empty()) {
            kodik_log_skip(skip_segments);
            if (out_skip) *out_skip = skip_segments;
        }
    }

    JsonValue body;
    if (!parse_json(*resp, &body) || !jv_is_object(&body)) {
        printf("[KODIK] invalid JSON response\n");
        return empty;
    }

    const JsonValue *links_val = obj_get(&body, "links");
    if (!links_val || links_val->type != JsonValue::Type::Object) {
        printf("[KODIK] no 'links' object in response\n");
        return empty;
    }
    printf("[KODIK] found %zu quality groups\n", links_val->object.size());

    VideoLinks result;
    for (const auto &kv : links_val->object) {
        const char *quality = kv.first.c_str();
        const JsonValue &sources_val = kv.second;
        if (sources_val.type != JsonValue::Type::Array) continue;

        for (const auto &source : sources_val.array) {
            if (!jv_is_object(&source)) continue;

            const JsonValue *src_val = obj_get(&source, "src");
            std::string decoded = jv_string(src_val);
            if (decoded.empty()) continue;

            decoded = trim(decoded);

            bool is_absolute = starts_with(decoded, "http://") || starts_with(decoded, "https://");
            bool is_root_relative = starts_with(decoded, "/");
            if (!is_absolute && !is_root_relative) {
                decoded = kodik_obfuscate_decode(decoded);
            }

            std::string resolved;
            if (!resolve_url(decoded, &link, &resolved)) continue;

            IVideoSource src;
            src.src = resolved;
            const JsonValue *type_val = obj_get(&source, "type");
            if (type_val && type_val->type == JsonValue::Type::String) {
                src.type = type_val->str;
            }
            src.headers.clear();
            src.headers.emplace_back("Referer", "https://kodikplayer.com/");
            result[quality].push_back(src);
        }
    }

    return result;
}

// ----- OK (ok.ru) -----

static const char *kOkUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/96.0.4664.45 Safari/537.36";

static VideoLinks ok_get_direct_links(const std::string &link) {
    VideoLinks empty;

    std::vector<newpipe::HttpHeader> headers;
    headers.emplace_back("User-Agent", kOkUserAgent);
    newpipe::HttpsHttpClient client;
    std::optional<std::string> page = client.get(link, headers);
    if (!page.has_value()) return empty;

    const std::string &html = *page;

    size_t dpos = html.find("data-options");
    if (dpos == std::string::npos) return empty;
    size_t eq = html.find('=', dpos);
    if (eq == std::string::npos) return empty;
    eq++;
    while (eq < html.size() && (html[eq] == ' ' || html[eq] == '\t')) eq++;
    if (eq >= html.size()) return empty;

    char quote = html[eq];
    if (quote != '"' && quote != '\'') return empty;
    eq++;
    size_t qend = html.find(quote, eq);
    if (qend == std::string::npos) return empty;
    std::string attribute = html.substr(eq, qend - eq);

    attribute = html_entity_decode(attribute);

    JsonValue root;
    if (!parse_json(attribute, &root) || root.type != JsonValue::Type::Object) {
        return empty;
    }

    const JsonValue *flashvars = obj_get(&root, "flashvars");
    if (!jv_is_object(flashvars)) {
        return empty;
    }

    const JsonValue *metadata_raw = obj_get(flashvars, "metadata");
    if (!metadata_raw) {
        return empty;
    }

    const JsonValue *metadata = nullptr;
    bool metadata_owned = false;
    JsonValue metadata_parsed;
    if (metadata_raw->type == JsonValue::Type::String) {
        if (parse_json(metadata_raw->str, &metadata_parsed) && metadata_parsed.type == JsonValue::Type::Object) {
            metadata = &metadata_parsed;
            metadata_owned = true;
        } else {
            return empty;
        }
    } else if (metadata_raw->type == JsonValue::Type::Object) {
        metadata = metadata_raw;
    } else {
        return empty;
    }

    const JsonValue *provider = obj_get(metadata, "provider");
    if (!provider || jv_string(provider) != "UPLOADED_ODKL") {
        return empty;
    }

    const JsonValue *is_live = obj_get(metadata, "isLive");
    if (is_live && is_live->type == JsonValue::Type::BoolTrue) {
        return empty;
    }

    const JsonValue *hls_url_val = obj_get(metadata, "hlsManifestUrl");
    std::string hls_url = jv_string(hls_url_val);
    if (hls_url.empty()) {
        return empty;
    }

    std::vector<newpipe::HttpHeader> hls_headers;
    hls_headers.emplace_back("User-Agent", kOkUserAgent);
    std::optional<std::string> hls_resp = client.get(hls_url, hls_headers);
    if (!hls_resp.has_value()) return VideoLinks();
    return parse_hls_master(*hls_resp, hls_url, hls_headers);
}

// ----- Rutube (rutube.ru) -----

static const char *kRutubeDomain = "rutube.ru";

static VideoLinks rutube_get_direct_links(const std::string &link) {
    VideoLinks empty;

    std::string video_id;
    size_t embed_pos = link.find("/play/embed/");
    if (embed_pos != std::string::npos) {
        size_t id_start = embed_pos + 10;
        size_t id_end = link.find_first_of("/?#", id_start);
        if (id_end == std::string::npos) id_end = link.size();
        video_id = link.substr(id_start, id_end - id_start);
        if (!video_id.empty() && video_id.back() == '/') video_id.pop_back();
    }
    if (video_id.empty()) return empty;

    std::string api_url = std::string("https://") + kRutubeDomain +
                          "/api/play/options/" + video_id +
                          "/?no_404=true&referer&pver=v2";

    newpipe::HttpsHttpClient client;
    std::vector<newpipe::HttpHeader> headers;
    std::optional<std::string> resp = client.get(api_url, headers);
    if (!resp.has_value()) return empty;

    JsonValue body;
    if (!parse_json(*resp, &body) || body.type != JsonValue::Type::Object) {
        return empty;
    }

    const JsonValue *balancer = obj_get(&body, "video_balancer");
    if (!jv_is_object(balancer)) {
        return empty;
    }

    const JsonValue *default_val = obj_get(balancer, "default");
    std::string balancer_url = jv_string(default_val);
    if (balancer_url.empty()) {
        return empty;
    }

    std::string resolved;
    if (!resolve_url(balancer_url, &api_url, &resolved)) {
        return empty;
    }

    std::vector<newpipe::HttpHeader> hls_headers;
    hls_headers.emplace_back("Referer", "https://rutube.ru/");
    hls_headers.emplace_back("User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
    std::optional<std::string> hls_resp = client.get(resolved, hls_headers);
    if (!hls_resp.has_value()) return VideoLinks();
    return parse_hls_master(*hls_resp, resolved, hls_headers);
}

// ----- Sibnet (sibnet.ru) -----

static VideoLinks sibnet_get_direct_links(const std::string &link) {
    VideoLinks empty;

    newpipe::HttpsHttpClient client;
    std::vector<newpipe::HttpHeader> headers;
    std::optional<std::string> page = client.get(link, headers);
    if (!page.has_value()) return empty;

    const std::string &html = *page;

    size_t src_pos = html.find("src :");
    if (src_pos == std::string::npos) src_pos = html.find("src:");
    if (src_pos == std::string::npos) return empty;

    size_t val_start = src_pos;
    while (val_start < html.size() && html[val_start] != ':') val_start++;
    if (val_start >= html.size()) return empty;
    val_start++;
    while (val_start < html.size() && (html[val_start] == ' ' || html[val_start] == '\t')) val_start++;
    if (val_start >= html.size()) return empty;

    char quote = html[val_start];
    if (quote != '"' && quote != '\'') return empty;
    val_start++;
    size_t val_end = html.find(quote, val_start);
    if (val_end == std::string::npos) return empty;
    std::string source = html.substr(val_start, val_end - val_start);
    if (source.empty()) return empty;

    std::string page_url = link;
    std::string source_url;
    if (!resolve_url(source, &page_url, &source_url)) return empty;

    std::vector<newpipe::HttpHeader> req_headers;
    req_headers.emplace_back("Referer", page_url);
    std::optional<std::string> resp = client.get(source_url, req_headers);
    if (!resp.has_value()) return empty;

    VideoLinks links;
    IVideoSource src;
    src.src = source_url;
    src.headers.clear();
    src.headers.emplace_back("Referer", page_url);
    links["unknown"].push_back(src);
    return links;
}

// ----- VK Video (vk.com) -----

static const char *kVkDomain = "vk.com";
static const char *kVkIosUserAgent =
    "com.vk.vkvideo.prod/822 (iPhone, iOS 16.7.7, iPhone10,4, Scale/2.0) SAK/1.119";

static VideoLinks vk_get_direct_links(const std::string &link) {
    VideoLinks empty;

    std::string oid, id_val, hash;
    size_t qpos = link.find('?');
    if (qpos != std::string::npos) {
        std::string query = link.substr(qpos + 1);
        size_t pi = 0;
        while (pi < query.size()) {
            size_t eq = query.find('=', pi);
            size_t amp = query.find('&', pi);
            if (eq == std::string::npos) break;
            size_t val_start = eq + 1;
            size_t val_end = (amp == std::string::npos) ? query.size() : amp;
            std::string key = query.substr(pi, eq - pi);
            std::string val = query.substr(val_start, val_end - val_start);
            if (key == "oid") oid = val;
            if (key == "id") id_val = val;
            if (key == "hash") hash = val;
            pi = val_end + 1;
        }
    }

    if (oid.empty() || id_val.empty() || hash.empty()) return empty;

    {
        size_t oi = 0;
        if (oid[0] == '-') oi = 1;
        if (oi >= oid.size()) return empty;
        for (size_t i = oi; i < oid.size(); i++) if (!isdigit((unsigned char)oid[i])) return empty;
    }
    for (char c : id_val) if (!isdigit((unsigned char)c)) return empty;

    std::vector<newpipe::HttpHeader> headers;
    headers.emplace_back("User-Agent", kVkIosUserAgent);

    std::string device_id = generate_uuid_v4();

    std::string token_url = std::string("https://oauth.") + kVkDomain + "/oauth/get_anonym_token";
    token_url += "?client_id=51552953";
    token_url += "&client_secret=qgr0yWwXCrsxA1jnRtRX";
    token_url += "&device_id=";
    // url_encode
    static const char *hex = "0123456789ABCDEF";
    for (unsigned char c : device_id) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) { token_url += (char)c; }
        else { token_url += '%'; token_url += hex[c >> 4]; token_url += hex[c & 0x0F]; }
    }

    newpipe::HttpsHttpClient client;
    std::optional<std::string> token_resp = client.get(token_url, headers);
    if (!token_resp.has_value()) return empty;

    JsonValue token_root;
    if (!parse_json(*token_resp, &token_root) || token_root.type != JsonValue::Type::Object) {
        return empty;
    }

    const JsonValue *token_error = obj_get(&token_root, "error");
    if (token_error) return empty;

    const JsonValue *token_val = obj_get(&token_root, "token");
    std::string token_str = jv_string(token_val);
    if (token_str.empty()) return empty;

    std::string api_url = std::string("https://api.") + kVkDomain + "/method/video.get";

    std::string post_body;
    post_body += "anonymous_token=";
    // encode token_str
    for (unsigned char c : token_str) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) { post_body += (char)c; }
        else { post_body += '%'; post_body += hex[c >> 4]; post_body += hex[c & 0x0F]; }
    }
    post_body += "&device_id=";
    for (unsigned char c : device_id) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) { post_body += (char)c; }
        else { post_body += '%'; post_body += hex[c >> 4]; post_body += hex[c & 0x0F]; }
    }
    post_body += "&lang=en&v=5.244&videos=";
    std::string videos = oid + "_" + id_val + "_" + hash;
    for (unsigned char c : videos) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) { post_body += (char)c; }
        else { post_body += '%'; post_body += hex[c >> 4]; post_body += hex[c & 0x0F]; }
    }

    std::vector<newpipe::HttpHeader> post_headers;
    post_headers.emplace_back("User-Agent", kVkIosUserAgent);
    post_headers.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    std::optional<std::string> api_resp = client.post(api_url, post_body, post_headers);
    if (!api_resp.has_value()) return empty;

    JsonValue body;
    if (!parse_json(*api_resp, &body) || body.type != JsonValue::Type::Object) {
        return empty;
    }

    const JsonValue *api_error = obj_get(&body, "error");
    if (api_error) return empty;

    const JsonValue *response_obj = obj_get(&body, "response");
    if (!jv_is_object(response_obj)) return empty;

    const JsonValue *items = obj_get(response_obj, "items");
    if (!items || items->type != JsonValue::Type::Array || items->array.empty()) return empty;

    const JsonValue *video = &items->array[0];
    if (!jv_is_object(video)) return empty;

    const JsonValue *files = obj_get(video, "files");
    if (!jv_is_object(files)) return empty;

    const JsonValue *hls_val = obj_get(files, "hls");
    std::string hls = jv_string(hls_val);
    if (hls.empty()) return empty;

    std::string hls_resolved;
    if (!resolve_url(hls, nullptr, &hls_resolved)) hls_resolved = hls;

    std::vector<newpipe::HttpHeader> stream_headers = headers;
    stream_headers.emplace_back("Referer", "https://vk.com/");
    std::optional<std::string> hls_resp = client.get(hls_resolved, stream_headers);
    if (!hls_resp.has_value()) return VideoLinks();
    return parse_hls_master(*hls_resp, hls_resolved, stream_headers);
}

// ============================================================================
// Router: pick a parser by domain
// ============================================================================

static bool host_matches(const std::string &host, const std::string &domain) {
    if (host == domain) return true;
    if (host.size() > domain.size() + 1 && host[host.size() - domain.size() - 1] == '.' &&
        host.compare(host.size() - domain.size(), domain.size(), domain) == 0) {
        return true;
    }
    return false;
}

static std::string host_of_url(const std::string &url) {
    size_t p = url.find("://");
    size_t start = (p == std::string::npos) ? 0 : p + 3;
    size_t end = url.find_first_of("/?#:", start);
    return url.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// Returns the parser result for a given URL, or empty if unsupported.
// `out_skip` receives timecodes from hosts that provide them (Kodik).
static VideoLinks resolve_links_for_url(const std::string &link,
                                       std::vector<anime::SkipSegment> *out_skip = nullptr) {
    std::string host = host_of_url(link);
    if (host.compare(0, 4, "www.") == 0) host = host.substr(4);

    if (host_matches(host, "aniliberty.top")) return anilibria_get_direct_links(link);
    if (host_matches(host, "kodikplayer.com"))
        return kodik_get_direct_links(link, std::string(), out_skip);
    if (host_matches(host, "ok.ru")) return ok_get_direct_links(link);
    if (host_matches(host, "rutube.ru")) return rutube_get_direct_links(link);
    if (host_matches(host, "sibnet.ru")) return sibnet_get_direct_links(link);
    if (host_matches(host, "vk.com")) return vk_get_direct_links(link);

    return VideoLinks();
}

// Pick the best quality from VideoLinks: prefers 1080 > 720 > 480 > unknown.
// Also prefer the first source with the highest quality that has a valid src.
static std::optional<IVideoSource> pick_best_source(const VideoLinks &links) {
    static const char *qualities[] = { "1080", "720", "480", "unknown" };
    for (const char *q : qualities) {
        auto it = links.find(q);
        if (it != links.end() && !it->second.empty()) {
            return it->second.front();
        }
    }
    return std::nullopt;
}

// ============================================================================
// Public API
// ============================================================================

static bool has_media_extension(const std::string &url) {
    size_t end = url.find_first_of("?#");
    std::string path = url.substr(0, end);
    for (char &c : path) c = (char)tolower((unsigned char)c);
    static const char *exts[] = { ".m3u8", ".mp4", ".mkv", ".webm", ".ts", ".mpd" };
    for (const char *ext : exts) {
        size_t n = strlen(ext);
        if (path.size() >= n && path.compare(path.size() - n, n, ext) == 0) return true;
    }
    return false;
}

namespace anime {

std::optional<AnimeStream> resolve_episode(const AnimeEpisode &episode) {
    std::string url = episode.url;
    if (url.compare(0, 2, "//") == 0) url = "https:" + url;

    if (url.empty()) {
        newpipe::log_line("anime: resolve_episode: empty url");
        return std::nullopt;
    }
    if (!starts_with(url, "http://") && !starts_with(url, "https://")) {
        newpipe::logf("anime: resolve_episode: unsupported url=%s", url.c_str());
        return std::nullopt;
    }

    newpipe::logf("anime: resolving episode url=%s", url.c_str());

    AnimeStream stream;
    stream.title = episode.name.empty() ? ("Серия " + std::to_string(episode.position)) : episode.name;
    stream.quality = "unknown";

    // Direct media link (HLS/MP4/etc.) — give it to mpv as-is.
    if (has_media_extension(url)) {
        stream.url = url;
        newpipe::logf("anime: direct media url=%s", stream.url.c_str());
        return stream;
    }

    // Known third-party player page — run the site parser.
    std::vector<SkipSegment> skip_segments;
    VideoLinks links = resolve_links_for_url(url, &skip_segments);
    if (!links.empty()) {
        auto best = pick_best_source(links);
        if (best.has_value()) {
            stream.url = best->src;
            stream.quality = "unknown";
            for (const auto &kv : links) {
                for (const auto &src : kv.second) {
                    if (src.src == best->src) { stream.quality = kv.first; break; }
                }
                if (stream.quality != "unknown") break;
            }
            stream.headers.clear();
            for (const auto &h : best->headers) {
                stream.headers.push_back(h.name + ": " + h.value);
            }
            stream.skip_segments = skip_segments;
            newpipe::logf("anime: resolved url=%s quality=%s headers=%zu",
                 stream.url.c_str(), stream.quality.c_str(), stream.headers.size());
            return stream;
        }
    }

    // Not an iframe page (e.g. a plain URL) — try to open it directly.
    if (!episode.iframe) {
        stream.url = url;
        newpipe::logf("anime: fallback direct url=%s", stream.url.c_str());
        return stream;
    }

    newpipe::logf("anime: no links for url=%s", url.c_str());
    return std::nullopt;
}

bool is_anime_url(const std::string &url) {
    std::string host = host_of_url(url);
    if (host.compare(0, 4, "www.") == 0) host = host.substr(4);
    return host_matches(host, "aniliberty.top") ||
           host_matches(host, "kodikplayer.com") ||
           host_matches(host, "ok.ru") ||
           host_matches(host, "rutube.ru") ||
           host_matches(host, "sibnet.ru") ||
           host_matches(host, "vk.com");
}

}  // namespace anime
