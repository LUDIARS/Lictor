// Domain: session-coordination
#include "lictor/report_append_error.hpp"

#include "lictor/jsutil.hpp"

namespace lictor {

bool is_missing_report_response(int status, const std::string& text) {
    if (status != 404) return false;
    const auto body = js::parse(text);
    if (!body || !(body->is_object() || body->is_array())) return false;
    const Json* e = body->find("error");
    return e && e->is_string() && e->as_string() == "report_not_found";
}

}  // namespace lictor
