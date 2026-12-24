// Domain: session-coordination
#pragma once
// src/vestigium.ts: observability is best-effort.
//
// Port deviation: there is no `@ludiars/vestigium` package for the C++ build.
// The default loader reports it as unavailable, so the call degrades exactly as
// the TS one does when the package cannot be loaded.
#include <functional>
#include <string>

namespace lictor {

struct VestigiumInstallOptions {
    std::string service_code;
    bool capture_console = false;
    bool pino_transport = false;
};

struct VestigiumModule {
    std::function<void(const VestigiumInstallOptions&)> install;
};

// load throws when the module is unavailable; empty = the default loader.
void install_vestigium_best_effort(const std::function<VestigiumModule()>& load = {});

}  // namespace lictor
