// Domain: native-runtime
#pragma once
// process.on("SIGINT" | "SIGTERM" | "SIGHUP", fn). Handlers run under the js
// lock on their own task. Registering a handler replaces the default action
// (terminate) for that signal, as in Node. On Windows SIGINT is Ctrl+C /
// Ctrl+Break and SIGTERM / SIGHUP are console close / logoff / shutdown.
#include <functional>
#include <string>

namespace lictor::signals {

void on(const std::string& name, std::function<void()> fn);

}  // namespace lictor::signals
