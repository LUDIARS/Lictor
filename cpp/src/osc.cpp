// Domain: transcript-observation
#include "lictor/osc.hpp"

#include "lictor/text.hpp"

namespace lictor::osc {

Terminal& stdout_terminal() {
    static Terminal* t = new Terminal(1);
    return *t;
}

std::string sanitize_title(std::string_view text) { return lictor::sanitize_title(text); }
void set_title(std::string_view text) { stdout_terminal().set_title(text); }
void reset_title() { stdout_terminal().reset_title(); }

}  // namespace lictor::osc
