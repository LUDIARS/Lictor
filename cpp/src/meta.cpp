// Domain: session-coordination
#include "lictor/meta.hpp"

#include "lictor/platform.hpp"
#include "lictor/process.hpp"
#include "lictor/rt.hpp"

namespace lictor {

const char* node_platform() {
#if defined(_WIN32)
    return "win32";
#elif defined(__APPLE__)
    return "darwin";
#elif defined(__FreeBSD__)
    return "freebsd";
#else
    return "linux";
#endif
}

Meta gather_base_meta() {
    Meta m;
    m.lictor_pid = proc::self_pid();
    m.parent_pid = proc::parent_pid();
    m.cwd = platform::current_dir();
    m.start_iso = rt::iso_now();
    m.hostname = fsx::hostname();
    m.platform = node_platform();
    m.wt_session = platform::getenv_utf8("WT_SESSION");
    m.term_program = platform::getenv_utf8("TERM_PROGRAM");
    m.term = platform::getenv_utf8("TERM");
    return m;
}

Json Meta::to_json() const {
    Json o = Json::object();
    o.set("lictor_pid", static_cast<double>(lictor_pid));
    o.set("parent_pid", static_cast<double>(parent_pid));
    o.set("cwd", cwd);
    o.set("start_iso", start_iso);
    o.set("hostname", hostname);
    o.set("platform", platform);
    o.set("wt_session", json_opt_string(wt_session));
    o.set("term_program", json_opt_string(term_program));
    o.set("term", json_opt_string(term));
    o.set("provider", json_opt_string(provider));
    o.set("session_id", json_opt_string(session_id));
    o.set("persona", persona ? *persona : Json(nullptr));
    o.set("role_label", json_opt_string(role_label));
    o.set("discord", discord ? discord->to_json() : Json(nullptr));
    return o;
}

}  // namespace lictor
