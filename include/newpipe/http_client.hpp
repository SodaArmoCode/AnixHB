#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <vector>

namespace newpipe {

struct HttpHeader {
    std::string name;
    std::string value;
    HttpHeader() = default;
    HttpHeader(const char *n, const char *v) : name(n), value(v) {}
    HttpHeader(const std::string &n, const std::string &v) : name(n), value(v) {}
    // Parse a single "Key: Value" string.
    explicit HttpHeader(const std::string &header_line) {
        size_t colon = header_line.find(':');
        if (colon != std::string::npos) {
            name = header_line.substr(0, colon);
            value = header_line.substr(colon + 1);
            if (!value.empty() && value[0] == ' ') value = value.substr(1);
        } else {
            name = header_line;
            value = "";
        }
    }
};

class HttpClient {
public:
    virtual ~HttpClient() = default;

    virtual std::optional<std::string> get(
        const std::string& url,
        const std::vector<HttpHeader>& headers = {}) = 0;

    virtual std::optional<std::string> post(
        const std::string& url,
        const std::string& body,
        const std::vector<HttpHeader>& headers = {}) = 0;
};

class HttpsHttpClient final : public HttpClient {
public:
    // A request in flight gives up soon (within about a second) once *flag becomes true.
    void set_abort_flag(const std::atomic<bool>* flag) { abort_flag_ = flag; }

    std::optional<std::string> get(
        const std::string& url,
        const std::vector<HttpHeader>& headers = {}) override;

    std::optional<std::string> post(
        const std::string& url,
        const std::string& body,
        const std::vector<HttpHeader>& headers = {}) override;

private:
    const std::atomic<bool>* abort_flag_ = nullptr;
};

}  // namespace newpipe
