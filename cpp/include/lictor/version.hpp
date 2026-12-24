// Domain: session-coordination
#pragma once
// src/version.ts: the single source of the version string. The C++ build bakes
// it in from package.json at configure time (no file read at run time).
namespace lictor {
extern const char* const kLictorVersion;
inline constexpr const char* kLictorName = "lictor";
}  // namespace lictor
