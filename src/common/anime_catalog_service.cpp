#include "anime/anime_catalog_service.hpp"

#include "newpipe/app_paths.hpp"
#include "newpipe/http_client.hpp"
#include "newpipe/log.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <cstring>
#include <map>
#include <string>
#include <vector>

// Minimal JSON parser (subset of what anixhblegacy's json_parser provides).
// We parse only what the Anixart API returns: objects, arrays, strings, numbers, bools.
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
    next(); // opening quote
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
                case 'u': {
                    auto read_hex4 = [&]() -> unsigned {
                        unsigned v = 0;
                        for (int i = 0; i < 4 && p < end; i++) {
                            char h = next();
                            v <<= 4;
                            if (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
                        }
                        return v;
                    };
                    unsigned cp = read_hex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        unsigned low = read_hex4();
                        if (low >= 0xDC00 && low <= 0xDFFF)
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    if (cp < 0x80) {
                        s += (char)cp;
                    } else if (cp < 0x800) {
                        s += (char)(0xC0 | (cp >> 6));
                        s += (char)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        s += (char)(0xE0 | (cp >> 12));
                        s += (char)(0x80 | ((cp >> 6) & 0x3F));
                        s += (char)(0x80 | (cp & 0x3F));
                    } else {
                        s += (char)(0xF0 | (cp >> 18));
                        s += (char)(0x80 | ((cp >> 12) & 0x3F));
                        s += (char)(0x80 | ((cp >> 6) & 0x3F));
                        s += (char)(0x80 | (cp & 0x3F));
                    }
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
    if (p + 4 <= end && std::strncmp(p, "true", 4) == 0) {
        p += 4; out.type = JsonValue::Type::BoolTrue; return true;
    }
    if (p + 5 <= end && std::strncmp(p, "false", 5) == 0) {
        p += 5; out.type = JsonValue::Type::BoolFalse; return true;
    }
    if (p + 4 <= end && std::strncmp(p, "null", 4) == 0) {
        p += 4; out.type = JsonValue::Type::Null; return true;
    }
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

std::string json_get_str(const JsonValue &obj, const char *key) {
    auto it = obj.object.find(key);
    if (it == obj.object.end()) return {};
    if (it->second.type == JsonValue::Type::String) return it->second.str;
    if (it->second.type == JsonValue::Type::Number) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", it->second.number);
        return buf;
    }
    return {};
}

int64_t json_get_int(const JsonValue &obj, const char *key) {
    auto it = obj.object.find(key);
    if (it == obj.object.end()) return 0;
    if (it->second.type == JsonValue::Type::Number) return (int64_t)it->second.number;
    return 0;
}

double json_get_double(const JsonValue &obj, const char *key) {
    auto it = obj.object.find(key);
    if (it == obj.object.end()) return 0.0;
    if (it->second.type == JsonValue::Type::Number) return it->second.number;
    return 0.0;
}

bool json_get_bool(const JsonValue &obj, const char *key) {
    auto it = obj.object.find(key);
    if (it == obj.object.end()) return false;
    return it->second.type == JsonValue::Type::BoolTrue;
}

const JsonValue *json_get_obj(const JsonValue &obj, const char *key) {
    auto it = obj.object.find(key);
    if (it == obj.object.end()) return nullptr;
    return &it->second;
}


}  // namespace

namespace anime {

const char *error_text(Error e) {
    switch (e) {
        case Error::Ok:              return "OK";
        case Error::Network:         return "Нет связи с сервером";
        case Error::Http:            return "Сервер вернул ошибку";
        case Error::BadResponse:     return "Некорректный ответ сервера";
        case Error::Api:             return "Ошибка API";
        case Error::InvalidLogin:    return "Неверный логин";
        case Error::InvalidPassword: return "Неверный пароль";
        case Error::Unauthorized:    return "Сессия устарела, войдите снова";
        case Error::Banned:          return "Аккаунт заблокирован";
    }
    return "Неизвестная ошибка";
}

// Base URL of the Anixart-compatible API (same as anixhblegacy).
static const char *kBaseUrl = "https://api-s.anixsekai.com";
// Some API methods require a mobile Anixart client User-Agent.
static const char *kApiUserAgent = "Anixart/11.1 (Android 13; Pixel 7)";
static const char *kSessionFile = "session.txt";

// Profile session state (token from /auth/signIn).
static std::string g_token;
static int64_t g_profile_id = 0;
static std::string g_login;

// ---- Helpers ----

static std::string url_encode(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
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

static std::string json_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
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

// ---- Generic JSON request ----

static Error request(const std::string &path, const std::string *post_body, const char *content_type,
                     JsonValue *out, int *api_code = nullptr) {
    std::string url = std::string(kBaseUrl) + path;
    if (!g_token.empty() && path.rfind("/auth/", 0) != 0) {
        url += (path.find('?') == std::string::npos) ? "?token=" : "&token=";
        url += url_encode(g_token);
    }

    newpipe::HttpsHttpClient client;
    std::vector<newpipe::HttpHeader> headers;
    headers.emplace_back("User-Agent", kApiUserAgent);
    if (content_type) {
        headers.emplace_back("Content-Type", content_type);
    }

    std::optional<std::string> body;
    if (post_body) body = *post_body;

    std::optional<std::string> resp;
    if (post_body) {
        resp = client.post(url, *post_body, headers);
    } else {
        resp = client.get(url, headers);
    }

    if (!resp.has_value()) {
        printf("[API] %s %s -> network error\n", post_body ? "POST" : "GET", path.c_str());
        return Error::Network;
    }

    // We don't have easy access to the HTTP status code from HttpsHttpClient (it returns nullopt on error).
    // The client already filters out non-2xx responses, so if we got here it's 2xx.
    printf("[API] %s %s -> ok bytes=%zu\n", post_body ? "POST" : "GET", path.c_str(), resp->size());

    JsonValue root;
    JsonParser parser;
    parser.p = resp->c_str();
    parser.end = parser.p + resp->size();
    if (!parser.parse_value(root) || root.type != JsonValue::Type::Object) {
        return Error::BadResponse;
    }

    int code = (int)json_get_int(root, "code");
    if (api_code) *api_code = code;
    if (code == 401) return Error::Unauthorized;
    if (code == 403) return Error::Banned;
    if (code != 0) {
        printf("[API] %s: code=%d\n", path.c_str(), code);
        return Error::Api;
    }

    *out = std::move(root);
    return Error::Ok;
}

static AnimeRelease parse_release(const JsonValue &obj) {
    AnimeRelease r;
    r.id = json_get_int(obj, "id");
    r.title_ru = json_get_str(obj, "title_ru");
    if (r.title_ru.empty()) r.title_ru = json_get_str(obj, "titleRu");
    r.title_original = json_get_str(obj, "title_original");
    if (r.title_original.empty()) r.title_original = json_get_str(obj, "titleOriginal");
    r.description = json_get_str(obj, "description");
    r.year = json_get_str(obj, "year");
    r.episodes_released = json_get_int(obj, "episodes_released");
    if (r.episodes_released == 0) r.episodes_released = json_get_int(obj, "episodesReleased");
    r.episodes_total = json_get_int(obj, "episodes_total");
    if (r.episodes_total == 0) r.episodes_total = json_get_int(obj, "episodesTotal");

    // Poster/cover: the live API returns the full URL in "image".
    r.poster_url = json_get_str(obj, "image");
    if (r.poster_url.empty()) r.poster_url = json_get_str(obj, "poster_url");
    if (r.poster_url.empty()) r.poster_url = json_get_str(obj, "posterUrl");
    if (r.poster_url.empty()) r.poster_url = json_get_str(obj, "cover");
    if (r.poster_url.empty()) r.poster_url = json_get_str(obj, "cover_url");
    r.grade = json_get_double(obj, "grade");
    r.genres = json_get_str(obj, "genres");

    if (const JsonValue *cat = json_get_obj(obj, "category")) {
        if (cat->type == JsonValue::Type::Object) r.category = json_get_str(*cat, "name");
    }
    if (const JsonValue *st = json_get_obj(obj, "status")) {
        if (st->type == JsonValue::Type::Object) r.status_name = json_get_str(*st, "name");
    }
    r.country = json_get_str(obj, "country");
    r.director = json_get_str(obj, "director");
    r.author = json_get_str(obj, "author");
    r.studio = json_get_str(obj, "studio");
    r.source = json_get_str(obj, "source");
    r.release_date = json_get_str(obj, "release_date");
    r.duration = (int)json_get_int(obj, "duration");
    r.age_rating = (int)json_get_int(obj, "age_rating");
    r.votes = json_get_int(obj, "rating");
    if (r.votes == 0) r.votes = json_get_int(obj, "vote_count");
    r.related_count = json_get_int(obj, "related_count");
    r.last_view_episode = 0;
    if (const JsonValue *lve = json_get_obj(obj, "last_view_episode")) {
        if (lve->type == JsonValue::Type::Object) {
            r.last_view_episode = (int)json_get_int(*lve, "position");
        } else if (lve->type == JsonValue::Type::Number) {
            r.last_view_episode = (int)lve->number;
        }
    }
    r.is_viewed = json_get_bool(obj, "is_viewed");
    r.profile_list_status = (int)json_get_int(obj, "profile_list_status");
    if (const JsonValue *rel = json_get_obj(obj, "related")) {
        if (rel->type == JsonValue::Type::Object) {
            r.related_id = json_get_int(*rel, "id");
            r.related_name = json_get_str(*rel, "name_ru");
            if (r.related_name.empty()) r.related_name = json_get_str(*rel, "name");
        }
    }

    return r;
}

static void parse_release_list(const JsonValue &root, std::vector<AnimeRelease> *out) {
    const JsonValue *list = json_get_obj(root, "content");
    if (!list) list = json_get_obj(root, "releases");
    if (!list || list->type != JsonValue::Type::Array) return;
    for (const auto &item : list->array) {
        if (item.type == JsonValue::Type::Object) out->push_back(parse_release(item));
    }
}

static std::vector<AnimeRelease> parse_release_array(const JsonValue &root) {
    std::vector<AnimeRelease> out;
    if (root.type == JsonValue::Type::Array) {
        for (const auto &item : root.array) {
            if (item.type == JsonValue::Type::Object) out.push_back(parse_release(item));
        }
    }
    return out;
}

// ---- Public API ----

bool has_token() { return !g_token.empty(); }
const std::string &current_token() { return g_token; }

void clear_session() {
    g_token.clear();
    g_profile_id = 0;
    g_login.clear();
    std::remove(newpipe::app_file_path(kSessionFile).c_str());
}

bool load_saved_session(AnimeProfile *out) {
    std::ifstream file(newpipe::app_file_path(kSessionFile));
    if (!file.is_open()) return false;
    std::string id_line, login_line, token_line;
    if (!std::getline(file, id_line) || !std::getline(file, login_line) || !std::getline(file, token_line)) {
        return false;
    }
    if (!login_line.empty() && login_line.back() == '\r') login_line.pop_back();
    if (!token_line.empty() && token_line.back() == '\r') token_line.pop_back();
    if (token_line.empty()) return false;
    g_profile_id = std::strtoll(id_line.c_str(), nullptr, 10);
    g_login = login_line;
    g_token = token_line;
    if (out) {
        out->id = g_profile_id;
        out->login = g_login;
        out->token = g_token;
    }
    printf("[API] session loaded login=%s\n", g_login.c_str());
    return true;
}

bool save_saved_session(const AnimeProfile &profile) {
    std::ofstream file(newpipe::app_file_path(kSessionFile));
    if (!file.is_open()) return false;
    file << profile.id << "\n" << profile.login << "\n" << profile.token << "\n";
    return file.good();
}

Error sign_in(const std::string &login, const std::string &password, AnimeProfile *out) {
    std::string body = "login=" + url_encode(login) + "&password=" + url_encode(password);
    JsonValue json;
    int code = 0;
    Error e = request("/auth/signIn", &body, "application/x-www-form-urlencoded", &json, &code);
    if (e != Error::Ok) {
        if (e == Error::Api && code == 2) return Error::InvalidLogin;
        if (e == Error::Api && code == 3) return Error::InvalidPassword;
        return e;
    }
    const JsonValue *profile = json_get_obj(json, "profile");
    const JsonValue *pt = json_get_obj(json, "profileToken");
    if (!pt) pt = json_get_obj(json, "profile_token");
    if (!profile || !pt) return Error::BadResponse;
    std::string token = json_get_str(*pt, "token");
    if (token.empty()) return Error::BadResponse;

    AnimeProfile p;
    p.id = json_get_int(*profile, "id");
    p.login = json_get_str(*profile, "login");
    if (p.login.empty()) p.login = json_get_str(*profile, "username");
    p.token = token;
    g_token = token;
    g_profile_id = p.id;
    g_login = p.login;
    if (out) *out = p;
    printf("[API] sign_in ok login=%s\n", p.login.c_str());
    return Error::Ok;
}

Error get_profile_list(int status, int page, std::vector<AnimeRelease> *out) {
    JsonValue json;
    Error e = request("/profile/list/all/" + std::to_string(status) + "/" + std::to_string(page),
                      nullptr, nullptr, &json);
    if (e != Error::Ok) return e;
    parse_release_list(json, out);
    return Error::Ok;
}

Error mark_watched(int64_t release_id, int64_t source_id, int position) {
    std::string empty;
    JsonValue json;
    return request("/episode/watch/" + std::to_string(release_id) + "/" + std::to_string(source_id) + "/" +
                   std::to_string(position), &empty, "application/x-www-form-urlencoded", &json);
}

Error add_history(int64_t release_id, int64_t source_id, int position) {
    JsonValue json;
    return request("/history/add/" + std::to_string(release_id) + "/" + std::to_string(source_id) + "/" +
                   std::to_string(position), nullptr, nullptr, &json);
}

Error search(const std::string &query, int page, std::vector<AnimeRelease> *out) {
    std::string body = "{\"query\":\"" + json_escape(query) + "\"}";
    JsonValue json;
    Error e = request("/search/releases/" + std::to_string(page), &body, "application/json", &json);
    if (e != Error::Ok) return e;
    parse_release_list(json, out);
    return Error::Ok;
}

Error filter_releases(const AnimeFilter &filter, int page, std::vector<AnimeRelease> *out,
                      int *total_pages, int *total_count) {
    std::string body = "{";
    if (filter.category_id > 0)
        body += "\"category_id\":" + std::to_string(filter.category_id) + ",";
    if (filter.status_id > 0)
        body += "\"status_id\":" + std::to_string(filter.status_id) + ",";
    if (filter.year > 0)
        body += "\"start_year\":" + std::to_string(filter.year) +
                ",\"end_year\":" + std::to_string(filter.year) + ",";
    body += "\"sort\":" + std::to_string(filter.sort) + "}";

    JsonValue json;
    Error e = request("/filter/" + std::to_string(page), &body, "application/json", &json);
    if (e != Error::Ok) return e;
    parse_release_list(json, out);
    if (total_pages) *total_pages = (int)json_get_int(json, "total_page_count");
    if (total_count) *total_count = (int)json_get_int(json, "total_count");
    return Error::Ok;
}

Error get_release_full(int64_t release_id, AnimeRelease *out,
                       std::vector<AnimeRelease> *related) {
    JsonValue json;
    Error e = request("/release/" + std::to_string(release_id), nullptr, nullptr, &json);
    if (e != Error::Ok) return e;
    const JsonValue *rel = json_get_obj(json, "release");
    if (!rel || rel->type != JsonValue::Type::Object) return Error::BadResponse;
    if (out) *out = parse_release(*rel);
    if (related) {
        related->clear();
        const JsonValue *list = json_get_obj(*rel, "related_releases");
        if (list && list->type == JsonValue::Type::Array) {
            for (const auto &item : list->array) {
                if (item.type == JsonValue::Type::Object) related->push_back(parse_release(item));
            }
        }
    }
    return Error::Ok;
}

Error get_release(int64_t release_id, AnimeRelease *out) {
    return get_release_full(release_id, out, nullptr);
}

Error get_related_releases(int64_t group_id, int page, std::vector<AnimeRelease> *out,
                           int *total_count) {
    JsonValue json;
    Error e = request("/related/" + std::to_string(group_id) + "/" + std::to_string(page),
                      nullptr, nullptr, &json);
    if (e != Error::Ok) return e;
    parse_release_list(json, out);
    if (total_count) *total_count = (int)json_get_int(json, "total_count");
    return Error::Ok;
}

Error get_dub_types(int64_t release_id, std::vector<AnimeDubType> *out) {
    JsonValue json;
    Error e = request("/episode/" + std::to_string(release_id), nullptr, nullptr, &json);
    if (e != Error::Ok) return e;
    const JsonValue *list = json_get_obj(json, "types");
    if (!list || list->type != JsonValue::Type::Array) return Error::BadResponse;
    for (const auto &t : list->array) {
        if (t.type != JsonValue::Type::Object) continue;
        AnimeDubType d;
        d.id = json_get_int(t, "id");
        d.name = json_get_str(t, "name");
        d.icon = json_get_str(t, "icon");
        d.workers = json_get_str(t, "workers");
        d.episodes_count = json_get_int(t, "episodes_count");
        if (d.episodes_count == 0) d.episodes_count = json_get_int(t, "episodesCount");
        d.views = json_get_int(t, "view_count");
        if (d.views == 0) d.views = json_get_int(t, "viewCount");
        d.is_sub = json_get_bool(t, "is_sub");
        if (!d.is_sub) d.is_sub = json_get_bool(t, "isSub");
        d.pinned = json_get_bool(t, "pinned");
        out->push_back(d);
    }
    return Error::Ok;
}

Error get_sources(int64_t release_id, int64_t dub_type_id, std::vector<AnimeSource> *out) {
    JsonValue json;
    Error e = request("/episode/" + std::to_string(release_id) + "/" + std::to_string(dub_type_id),
                      nullptr, nullptr, &json);
    if (e != Error::Ok) return e;
    const JsonValue *list = json_get_obj(json, "sources");
    if (!list || list->type != JsonValue::Type::Array) return Error::BadResponse;
    for (const auto &s : list->array) {
        if (s.type != JsonValue::Type::Object) continue;
        AnimeSource src;
        src.id = json_get_int(s, "id");
        src.name = json_get_str(s, "name");
        src.icon = json_get_str(s, "icon");
        if (const JsonValue *type = json_get_obj(s, "type")) {
            if (type->type == JsonValue::Type::Object) {
                if (src.icon.empty()) src.icon = json_get_str(*type, "icon");
                src.views = json_get_int(*type, "view_count");
                if (src.views == 0) src.views = json_get_int(*type, "viewCount");
            }
        }
        if (src.views == 0) src.views = json_get_int(s, "view_count");
        src.episodes_count = json_get_int(s, "episodes_count");
        if (src.episodes_count == 0) src.episodes_count = json_get_int(s, "episodesCount");
        out->push_back(src);
    }
    return Error::Ok;
}

Error get_episodes(int64_t release_id, int64_t dub_type_id, int64_t source_id,
                   std::vector<AnimeEpisode> *out) {
    JsonValue json;
    Error e = request("/episode/" + std::to_string(release_id) + "/" + std::to_string(dub_type_id) + "/" +
                      std::to_string(source_id), nullptr, nullptr, &json);
    if (e != Error::Ok) return e;
    const JsonValue *list = json_get_obj(json, "episodes");
    if (!list || list->type != JsonValue::Type::Array) return Error::BadResponse;
    for (const auto &it : list->array) {
        if (it.type != JsonValue::Type::Object) continue;
        AnimeEpisode ep;
        ep.id = json_get_int(it, "id");
        ep.position = (int)json_get_int(it, "position");
        ep.name = json_get_str(it, "name");
        ep.url = json_get_str(it, "url");
        ep.iframe = json_get_bool(it, "iframe");
        ep.is_watched = json_get_bool(it, "is_watched");
        if (!ep.is_watched) ep.is_watched = json_get_bool(it, "isWatched");
        ep.source_id = json_get_int(it, "source_id");
        if (ep.source_id == 0) ep.source_id = json_get_int(it, "sourceId");
        if (ep.source_id == 0) ep.source_id = source_id;
        out->push_back(ep);
    }
    return Error::Ok;
}

}  // namespace anime
