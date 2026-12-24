// Domain: native-runtime
#pragma once
// The few OS calls the hooks and the CLI need, with UTF-8 strings on every
// platform. On Windows the narrow CRT APIs (getenv, argv, fs::path::string)
// use the ANSI code page, which mangles Japanese user names and paths, so
// these go through the wide APIs and convert. Node always handed the TS code
// UTF-8/UTF-16 strings; this keeps the C++ port at the same level.
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lictor::platform {

// process.platform === "win32"
bool is_windows();

// process.env[key]; nullopt when unset.
std::optional<std::string> getenv_utf8(const std::string& key);
// delete process.env[key]. Not safe while another thread reads the environment.
void unsetenv_utf8(const std::string& key);
// process.argv.slice(1) as UTF-8 (Windows: GetCommandLineW, not the ANSI argv).
std::vector<std::string> args_utf8(int argc, char** argv);
// process.cwd() / os.homedir().
std::string current_dir();
std::string home_dir();

// UTF-8 text <-> std::filesystem::path without a code page in between.
std::filesystem::path to_fs_path(std::string_view utf8);
std::string from_fs_path(const std::filesystem::path& p);

// stdin/stdout as bytes (Windows: no CRLF translation, no ^Z handling).
void set_binary_stdio();
// Read stdin to EOF. Past `cap` bytes keeps draining (the writer never sees
// EPIPE) and sets too_large.
std::string read_stdin_all(std::size_t cap, bool& too_large);
// Read stdin until EOF or the timeout, whichever comes first.
std::string read_stdin_for(std::chrono::milliseconds timeout);
void write_stdout(std::string_view bytes);

// Write to a CRT file descriptor until done; false once it fails.
bool write_fd(int fd, std::string_view bytes);

}  // namespace lictor::platform
