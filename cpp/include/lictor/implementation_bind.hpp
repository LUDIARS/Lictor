// Domain: session-coordination
#pragma once
// src/implementation-bind.ts (LI-BIND-01)
#include <stdexcept>
#include <string>

#include "lictor/http.hpp"
#include "lictor/jsutil.hpp"

namespace lictor {

class ImplementationBindProxyError : public std::runtime_error {
public:
    ImplementationBindProxyError(int status_, Json body_)
        : std::runtime_error(body_.at("error").as_string()), status(status_), body(std::move(body_)) {}
    int status;  // 409 | 502
    Json body;   // { error, reason, stage, binding, guidance }
};
ImplementationBindProxyError unknown_implementation_bind();
Json request_implementation_bind(const std::string& base_url, const std::string& session_id, const std::string& cwd,
                                 const std::string& task, const http::Headers& auth_headers = {});

}  // namespace lictor
