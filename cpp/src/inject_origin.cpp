// Domain: context-injection
#include "lictor/inject_origin.hpp"

#include <regex>

#include "lictor/jsutil.hpp"

namespace lictor {

InjectClass classify_inject(const std::optional<std::string>& source) {
    if (!source) return InjectClass::Automatic;
    if (*source == "auto:session-end") return InjectClass::Lifecycle;
    static const std::regex human_re("^(discord|slack):([^:]+)");
    std::smatch m;
    if (!std::regex_search(*source, m, human_re)) return InjectClass::Automatic;
    return str::trim(m[2].str()).empty() ? InjectClass::Automatic : InjectClass::Human;
}

bool bypasses_marker_hold(const std::optional<std::string>& source) {
    return classify_inject(source) != InjectClass::Automatic;
}

}  // namespace lictor
