// Domain: native-runtime
#include "lictor/http.hpp"

#include <algorithm>
#include <memory>
#include <mutex>

#include "lictor/rt.hpp"
#include "portus/net.hpp"

namespace lictor::http {

namespace {
struct Mounts {
    std::mutex mu;
    std::vector<std::pair<std::string, std::shared_ptr<const Transport>>> entries;
};
Mounts& mounts() {
    static Mounts* m = new Mounts();  // lives until exit, like rt::loop()
    return *m;
}
}  // namespace

void mount(const std::string& base, Transport transport) {
    std::lock_guard lock(mounts().mu);
    std::erase_if(mounts().entries, [&](const auto& e) { return e.first == base; });
    if (transport) mounts().entries.emplace_back(base, std::make_shared<const Transport>(std::move(transport)));
}

Response request(const std::string& url, const Request& req) {
    if (!url.starts_with("http://") && !url.starts_with("https://")) {
        std::shared_ptr<const Transport> transport;
        std::string path;
        {
            std::lock_guard lock(mounts().mu);
            for (const auto& [base, carried] : mounts().entries) {
                if (!url.starts_with(base)) continue;
                transport = carried;
                path = url.substr(base.size());
            }
        }
        if (!transport) throw NetworkError("nothing in this process carries requests to " + url.substr(0, url.find('/')), false);
        rt::Await a;
        return (*transport)(path, req);
    }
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
