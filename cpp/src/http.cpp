// Domain: native-runtime
#include "lictor/http.hpp"

#include "lictor/rt.hpp"
#include "portus/net.hpp"

namespace lictor::http {

Response request(const std::string& url, const Request& req) {
    portus::FetchRequest fr;
    fr.method = req.method;
    if (req.body) {
        fr.body = *req.body;
        if (req.json_body) fr.headers.push_back({"content-type", "application/json"});
    }
    for (const auto& h : req.headers) fr.headers.push_back(h);
    // fetch() has no deadline of its own; Portus needs one, so use a long one.
    fr.timeout_ms = req.timeout_ms > 0 ? req.timeout_ms : 10 * 60 * 1000;
    fr.max_response_bytes = 64 * 1024 * 1024;
    portus::FetchResponse res;
    try {
        rt::Await a;
        res = portus::fetch(url, fr);
    } catch (const std::exception& e) {
        const std::string_view what = e.what();
        throw NetworkError(std::string("fetch failed: ") + e.what(),
                           !what.starts_with("cannot connect to ") && !what.starts_with("cannot resolve "));
    }
    Response out;
    out.status = res.status;
    out.body = std::move(res.body);
    for (const auto& [k, v] : res.headers.all()) out.headers.emplace_back(k, v);
    return out;
}

Response post_json(const std::string& url, const Json& body, int timeout_ms, Headers headers) {
    Request r;
    r.method = "POST";
    r.body = js::stringify(body);
    r.timeout_ms = timeout_ms;
    r.headers = std::move(headers);
    return request(url, r);
}

}  // namespace lictor::http
