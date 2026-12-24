// Domain: native-runtime
#pragma once
// fetch() replacement over Portus: blocking, releases the js lock while waiting.
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor::http {

using Headers = std::vector<std::pair<std::string, std::string>>;
// Headers worked out for each request (values that may change between requests).
using HeaderProvider = std::function<Headers()>;

struct Response {
    int status = 0;
    std::string body;
    Headers headers;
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
    Headers headers;
    int timeout_ms = 0;  // 0: no explicit deadline (fetch default); Portus' cap applies
};

Response request(const std::string& url, const Request& req);
// JSON.stringify(body) POST helper.
Response post_json(const std::string& url, const Json& body, int timeout_ms = 0, Headers headers = {});

}  // namespace lictor::http
