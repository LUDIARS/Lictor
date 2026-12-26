// Domain: test-support
#pragma once
// A test's own folder, and a pipe name that no other run uses.
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "lictor/jsutil.hpp"

namespace lictor::tests {

class Folder {
public:
    Folder() : name_("lictor-link-" + str::uuid()), path_(std::filesystem::temp_directory_path() / name_) {
        std::filesystem::create_directory(path_);
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all);
    }
    ~Folder() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    std::string file(const std::string& name) const { return (path_ / name).string(); }
    std::string write(const std::string& name, const std::string& text, std::filesystem::perms perms = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write) const {
        std::ofstream(path_ / name, std::ios::binary) << text;
        std::filesystem::permissions(path_ / name, perms);
        return file(name);
    }
    std::string pipe() const {
#ifdef _WIN32
        return name_;
#else
        return file("s");
#endif
    }

private:
    std::string name_;
    std::filesystem::path path_;
};

}  // namespace lictor::tests
