// Domain: registry-link
#pragma once
// Who a program runs as, and files that only the right accounts can touch. An account is the
// decimal uid on POSIX and the SID text on Windows.
#include <optional>
#include <stdexcept>
#include <string>

namespace lictor::link {

// A setting or a file that cannot be used. The text never holds a secret value.
class LinkError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The account behind a name ("lictor-link", "NT SERVICE\\LictorLink") or an account already in the form above.
std::optional<std::string> account_of(const std::string& name);
std::string own_account();

enum class Guard {
    secret,    // nobody else may read or change it
    settings,  // nobody else may change it
};
// The text of a file, at most 64 KiB. Throws LinkError, naming `what`, when it cannot be read or when
// another account could. The administrators of the PC do not count: nothing here keeps them out.
std::string read_guarded(const std::string& path, Guard guard, const std::string& what);

// Keeps other accounts, core dumps and debuggers away from the memory of this process, which will
// hold the key. Call it before anything else. Throws LinkError when it cannot.
void seal_process();

}  // namespace lictor::link
