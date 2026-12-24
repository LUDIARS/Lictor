// Domain: native-runtime
#pragma once
// node:fs calls that need more than std::filesystem: stat with the file's
// identity (device, inode, birth time) and exclusive creation.
#include <optional>
#include <string>

namespace lictor::fsx {

struct LStat {
    bool is_file = false;
    std::string dev;
    std::string ino;
    long long birth_sec = 0;
    long long birth_nsec = 0;
};
// lstatSync(path, { bigint: true, throwIfNoEntry: false }); nullopt for ENOENT, throws on other errors.
std::optional<LStat> lstat_file(const std::string& path);

struct FileStat {
    bool is_file = false;
    bool is_dir = false;
    double size = 0;
    double mtime_ms = 0;
    std::string identity;  // `${dev}:${ino}:${birthtimeMs}`
};
// statSync (follows links); nullopt on any error.
std::optional<FileStat> stat_path(const std::string& path);

// openSync(path, "wx") + writeSync(content) + closeSync. false when the file exists or cannot be created.
bool create_exclusive(const std::string& path, const std::string& content);

}  // namespace lictor::fsx
