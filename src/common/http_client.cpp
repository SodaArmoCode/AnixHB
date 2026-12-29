#include "newpipe/http_client.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

#ifdef __SWITCH__
#include <curl/curl.h>
#include <switch.h>
#endif

namespace newpipe {
namespace {

struct ParsedUrl {
    std::string scheme;
    std::string host;
    std::string path_and_query;
    int port = 443;
};

std::optional<ParsedUrl> parse_url(const std::string& url) {
    static const char* kPattern = R"(^(https?)://([^/:?#]+)(?::(\d+))?([^#]*)$)";
    // Minimal regex-free parse.
    size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return std::nullopt;
    ParsedUrl parsed;
    parsed.scheme = url.substr(0, scheme_end);
    size_t host_start = scheme_end + 3;
    size_t path_start = url.find('/', host_start);
    size_t port_start = url.find(':', host_start);

    if (path_start != std::string::npos && (port_start == std::string::npos || port_start > path_start)) {
        port_start = std::string::npos;
    }

    if (port_start != std::string::npos) {
        parsed.host = url.substr(host_start, port_start - host_start);
        size_t port_end = (path_start != std::string::npos) ? path_start : url.size();
        try {
            parsed.port = std::stoi(url.substr(port_start + 1, port_end - port_start - 1));
        } catch (...) {
            parsed.port = (parsed.scheme == "https") ? 443 : 80;
        }
        parsed.path_and_query = (path_start != std::string::npos) ? url.substr(path_start) : "/";
    } else {
        if (path_start != std::string::npos) {
            parsed.host = url.substr(host_start, path_start - host_start);
            parsed.path_and_query = url.substr(path_start);
        } else {
            parsed.host = url.substr(host_start);
            parsed.path_and_query = "/";
        }
        parsed.port = (parsed.scheme == "https") ? 443 : 80;
    }
    return parsed;
}

#ifdef __SWITCH__
bool has_user_agent(const std::vector<HttpHeader>& headers) {
    for (const auto& h : headers) {
        if (h.name.size() == 10) {
            std::string lower;
            for (char c : h.name) lower += (char)std::tolower((unsigned char)c);
            if (lower == "user-agent") return true;
        }
    }
    return false;
}

std::string error_excerpt(const std::string& body) {
    std::string text = body.substr(0, 200);
    for (char& ch : text) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        if (byte < 0x20 || byte == 0x7F) ch = ' ';
    }
    return text;
}

int progress_callback(void* clientp, long long dltotal, long long dlnow, long long ultotal,
                      long long ulnow) {
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    auto* flag = static_cast<const std::atomic<bool>*>(clientp);
    return (flag && flag->load()) ? 1 : 0;
}

size_t write_callback(void* contents, size_t size, size_t nmemb, void* userp) {
    const size_t total_size = size * nmemb;
    auto* output = static_cast<std::string*>(userp);
    output->append(static_cast<const char*>(contents), total_size);
    return total_size;
}

size_t header_callback(char* buffer, size_t size, size_t nitems, void* userp) {
    const size_t total_size = size * nitems;
    auto* output = static_cast<std::string*>(userp);
    output->append(buffer, total_size);
    return total_size;
}

// Seconds from a Retry-After header (number of seconds or an HTTP date). -1 if absent.
long parse_retry_after(const std::string& headers) {
    long retry_after = -1;
    size_t line_start = 0;
    while (line_start < headers.size()) {
        size_t line_end = headers.find('\n', line_start);
        if (line_end == std::string::npos) line_end = headers.size();
        std::string line = headers.substr(line_start, line_end - line_start);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        line_start = line_end + 1;
        const std::string key = "retry-after:";
        if (line.size() < key.size()) continue;
        bool match = true;
        for (size_t i = 0; i < key.size(); i++) {
            if (std::tolower((unsigned char)line[i]) != key[i]) {
                match = false;
                break;
            }
        }
        if (!match) continue;
        std::string value = line.substr(key.size());
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
        if (value.empty()) continue;
        bool numeric = true;
        for (char c : value) {
            if (!std::isdigit((unsigned char)c)) {
                numeric = false;
                break;
            }
        }
        if (numeric) {
            retry_after = std::strtol(value.c_str(), nullptr, 10);
        } else {
            const time_t when = curl_getdate(value.c_str(), nullptr);
            if (when != -1) {
                const time_t now = std::time(nullptr);
                retry_after = (when > now) ? (long)(when - now) : 0;
            }
        }
        break;
    }
    return retry_after;
}
#endif

}  // namespace

std::optional<std::string> HttpsHttpClient::get(
    const std::string& url,
    const std::vector<HttpHeader>& headers) {
#ifdef __SWITCH__
    last_info_ = HttpLastInfo{};
    CURL* curl = curl_easy_init();
    if (!curl) {
        last_info_.curl_code = -1;
        last_info_.curl_error = "curl_easy_init failed";
        std::fprintf(stderr, "http: curl_easy_init failed\n");
        return std::nullopt;
    }

    std::string response_body;
    std::string response_headers;
    struct curl_slist* header_list = nullptr;
    for (const auto& header : headers) {
        const std::string line = header.name + ": " + header.value;
        header_list = curl_slist_append(header_list, line.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    if (!has_user_agent(headers)) {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "Mozilla/5.0 (Nintendo Switch; Anime-Player)");
    }
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (abort_flag_) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, abort_flag_);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_callback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response_headers);

    const CURLcode result = curl_easy_perform(curl);
    long status_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);

    curl_slist_free_all(header_list);
    curl_easy_cleanup(curl);

    last_info_.curl_code = static_cast<int>(result);
    last_info_.http_status = status_code;
    last_info_.retry_after = parse_retry_after(response_headers);
    last_info_.received = response_body.size();
    last_info_.ok = (result == CURLE_OK && status_code >= 200 && status_code < 300);
    if (result != CURLE_OK) last_info_.curl_error = curl_easy_strerror(result);

    if (result != CURLE_OK || status_code < 200 || status_code >= 300) {
        std::fprintf(stderr, "http: GET failed url=%s curl=%d status=%ld body=%s\n",
                     url.c_str(), static_cast<int>(result), status_code,
                     error_excerpt(response_body).c_str());
        return std::nullopt;
    }

    std::fprintf(stderr, "http: GET ok url=%s bytes=%zu\n", url.c_str(), response_body.size());
    return response_body;
#else
    last_info_ = HttpLastInfo{};
    last_info_.curl_code = -1;
    last_info_.curl_error = "network not available on this platform";
    (void)url;
    (void)headers;
    return std::nullopt;
#endif
}

std::optional<std::string> HttpsHttpClient::post(
    const std::string& url,
    const std::string& body,
    const std::vector<HttpHeader>& headers) {
#ifdef __SWITCH__
    last_info_ = HttpLastInfo{};
    CURL* curl = curl_easy_init();
    if (!curl) {
        last_info_.curl_code = -1;
        last_info_.curl_error = "curl_easy_init failed";
        std::fprintf(stderr, "http: curl_easy_init failed\n");
        return std::nullopt;
    }

    std::string response_body;
    std::string response_headers;
    struct curl_slist* header_list = nullptr;
    for (const auto& header : headers) {
        const std::string line = header.name + ": " + header.value;
        header_list = curl_slist_append(header_list, line.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    if (!has_user_agent(headers)) {
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "Mozilla/5.0 (Nintendo Switch; Anime-Player)");
    }
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (abort_flag_) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, abort_flag_);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_callback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response_headers);

    const CURLcode result = curl_easy_perform(curl);
    long status_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);

    curl_slist_free_all(header_list);
    curl_easy_cleanup(curl);

    last_info_.curl_code = static_cast<int>(result);
    last_info_.http_status = status_code;
    last_info_.retry_after = parse_retry_after(response_headers);
    last_info_.received = response_body.size();
    last_info_.ok = (result == CURLE_OK && status_code >= 200 && status_code < 300);
    if (result != CURLE_OK) last_info_.curl_error = curl_easy_strerror(result);

    if (result != CURLE_OK || status_code < 200 || status_code >= 300) {
        std::fprintf(stderr, "http: POST failed url=%s curl=%d status=%ld body=%s\n",
                     url.c_str(), static_cast<int>(result), status_code,
                     error_excerpt(response_body).c_str());
        return std::nullopt;
    }

    std::fprintf(stderr, "http: POST ok url=%s bytes=%zu\n", url.c_str(), response_body.size());
    return response_body;
#else
    last_info_ = HttpLastInfo{};
    last_info_.curl_code = -1;
    last_info_.curl_error = "network not available on this platform";
    (void)url;
    (void)body;
    (void)headers;
    return std::nullopt;
#endif
}

}  // namespace newpipe
