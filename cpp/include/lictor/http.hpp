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
    using std::runtime_error::runtime_error;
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
