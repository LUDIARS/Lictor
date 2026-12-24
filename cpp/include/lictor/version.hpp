// Domain: session-coordination
#pragma once
// src/version.ts: the single source of the version string. The C++ build bakes
// it in from package.json at configure time (no file read at run time).
namespace lictor {
#ifndef LICTOR_VERSION_STRING
#define LICTOR_VERSION_STRING "0.0.0-unknown"
#endif
inline constexpr const char* kLictorVersion = LICTOR_VERSION_STRING;
inline constexpr const char* kLictorName = "lictor";
}  // namespace lictor
