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
    explicit NetworkError(const std::string& what, bool maybe_sent = true)
        : std::runtime_error(what), maybe_sent(maybe_sent) {}
    // False only when no connection was made, so the other side cannot have acted on the request.
    const bool maybe_sent;
};

struct Request {
    std::string method = "GET";
    std::optional<std::string> body;  // sent as application/json when json_body
    bool json_body = true;
    Headers headers;
    int timeout_ms = 0;  // 0: no explicit deadline (fetch default); Portus' cap applies
};

Response request(const std::string& url, const Request& req);

// Carries the requests whose URL is `base` + path some other way than HTTP. Called without the js
// lock, from any thread; it throws NetworkError as request() does.
using Transport = std::function<Response(const std::string& path, const Request& req)>;
// Replaces an earlier transport of the same base; an empty one takes it away.
void mount(const std::string& base, Transport transport);

// JSON.stringify(body) POST helper.
Response post_json(const std::string& url, const Json& body, int timeout_ms = 0, Headers headers = {});

}  // namespace lictor::http
