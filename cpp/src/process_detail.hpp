// Domain: native-runtime
#pragma once
// The per-platform half of process.cpp (process_posix.cpp / process_win.cpp).
#include <filesystem>
#include <string>
#include <vector>

#include "lictor/process.hpp"

namespace lictor::proc::detail {

// "" when unset. Names are case-insensitive on Windows.
std::string env_get(const Env& env, const std::string& key);
bool is_file(const std::filesystem::path& p);

// What a PATH search needs to know about the platform.
extern const char kPathListSeparator;
std::vector<std::string> executable_extensions(const Env& env);  // "" first
bool is_executable(const std::filesystem::path& p);              // p is a regular file
bool has_directory_part(const std::string& name);

// Names of the signals every C library has; the number for the others.
std::string standard_signal_name(int sig);

}  // namespace lictor::proc::detail
