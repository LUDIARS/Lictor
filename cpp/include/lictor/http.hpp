// Domain: native-runtime
#pragma once
// fetch() replacement over Portus: blocking, releases the js lock while waiting.
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor::http {

struct Response {
    int status = 0;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
    bool ok() const { return status >= 200 && status < 300; }
};

// A network failure / timeout (fetch() rejecting).
class NetworkError : public std::runtime_error {
public:
    explicit NetworkError(const std::string& what, bool maybe_sent = true)
        : std::runtime_error(what), maybe_sent(maybe_sent) {}
    // False only when no connection was made, so the other side cannot have acted on the request.
    const bool maybe_sent;
};

struct Request {
    std::string method = "GET";
    std::optional<std::string> body;  // sent as application/json when json_body
    bool json_body = true;
    std::vector<std::pair<std::string, std::string>> headers;
    int timeout_ms = 0;  // 0: no explicit deadline (fetch default); Portus' cap applies
};

Response request(const std::string& url, const Request& req);
// JSON.stringify(body) POST helper.
Response post_json(const std::string& url, const Json& body, int timeout_ms = 0);

}  // namespace lictor::http
