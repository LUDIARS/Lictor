// Domain: native-runtime
#include "lictor/jsutil.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <thread>

#include <windows.h>

#include "jsutil_detail.hpp"
#include "lictor/platform.hpp"

namespace lictor::fsx {

namespace fs = std::filesystem;
using platform::from_fs_path;
using platform::to_fs_path;

std::string tmp_dir() {
    for (const char* k : {"TEMP", "TMP"})
        if (auto v = platform::getenv_utf8(k); v && !v->empty()) {
            std::string p = *v;
            while (p.size() > 3 && (p.back() == '\\' || p.back() == '/')) p.pop_back();
            return p;
        }
    return platform::getenv_utf8("SystemRoot").value_or("C:\\Windows") + "\\temp";
}

std::string hostname() {
    wchar_t buf[256];
    DWORD n = 256;
    if (::GetComputerNameExW(ComputerNameDnsHostname, buf, &n)) {
        return from_fs_path(fs::path(std::wstring(buf, n)));
    }
    return "localhost";
}

void detail::write_new_file_synced(const std::string& path, std::string_view data) {
    HANDLE h = ::CreateFileW(to_fs_path(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create " + path);
    bool ok = true;
    while (ok && !data.empty()) {
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(data.size(), 0x40000000u));
        DWORD written = 0;
        ok = ::WriteFile(h, data.data(), chunk, &written, nullptr) && written > 0;
        data.remove_prefix(written);
    }
    ok = ok && ::FlushFileBuffers(h);
    ::CloseHandle(h);
    if (!ok) throw std::runtime_error("write failed: " + path);
}

void detail::replace_file(const std::string& from, const std::string& to) {
    // A reader that has `to` open without FILE_SHARE_DELETE makes the rename fail
    // for as long as it holds the handle, so try again for a moment.
    constexpr int kAttempts = 40;
    constexpr auto kPause = std::chrono::milliseconds(25);
    const fs::path src = to_fs_path(from);
    const fs::path dst = to_fs_path(to);
    for (int i = 0;; ++i) {
        if (::MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        const DWORD err = ::GetLastError();
        const bool busy = err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION;
        if (!busy || i + 1 >= kAttempts) throw std::runtime_error("rename failed: " + to + " (" + std::to_string(err) + ")");
        std::this_thread::sleep_for(kPause);
    }
}

}  // namespace lictor::fsx
