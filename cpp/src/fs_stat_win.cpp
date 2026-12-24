// Domain: native-runtime
#include "lictor/fs_stat.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>

#include <windows.h>

#include "lictor/js_json.hpp"
#include "lictor/platform.hpp"

namespace lictor::fsx {

namespace fs = std::filesystem;

std::optional<LStat> lstat_file(const std::string& path) {
    LStat st;
    const std::wstring wide = platform::to_fs_path(path).wstring();
    const DWORD attrs = ::GetFileAttributesW(wide.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return std::nullopt;
        throw std::runtime_error("lstat failed: " + path);
    }
    HANDLE h = ::CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("lstat failed: " + path);
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = ::GetFileInformationByHandle(h, &info);
    ::CloseHandle(h);
    if (!ok) throw std::runtime_error("lstat failed: " + path);
    st.is_file = (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0;
    st.dev = std::to_string(static_cast<unsigned long long>(info.dwVolumeSerialNumber));
    st.ino = std::to_string((static_cast<unsigned long long>(info.nFileIndexHigh) << 32) | info.nFileIndexLow);
    const long long ticks = static_cast<long long>((static_cast<unsigned long long>(info.ftCreationTime.dwHighDateTime) << 32) |
                                                   info.ftCreationTime.dwLowDateTime) -
                            116444736000000000LL;
    st.birth_sec = ticks / 10000000LL;
    st.birth_nsec = (ticks % 10000000LL) * 100;
    if (st.birth_nsec < 0) {
        st.birth_sec -= 1;
        st.birth_nsec += 1000000000LL;
    }
    return st;
}

std::optional<FileStat> stat_path(const std::string& path) {
    const fs::path p = platform::to_fs_path(path);
    HANDLE h = ::CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = ::GetFileInformationByHandle(h, &info);
    ::CloseHandle(h);
    if (!ok) return std::nullopt;
    const auto filetime_ms = [](const FILETIME& ft) {
        const std::uint64_t t = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        return (static_cast<double>(t) - 116444736000000000.0) / 10000.0;
    };
    FileStat st;
    st.is_dir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    st.is_file = !st.is_dir;
    st.size = static_cast<double>((static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow);
    st.mtime_ms = filetime_ms(info.ftLastWriteTime);
    const std::uint64_t ino = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    st.identity = std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(ino) + ":" +
                  js_number_to_string(filetime_ms(info.ftCreationTime));
    return st;
}

bool create_exclusive(const std::string& path, const std::string& content) {
    const fs::path p = platform::to_fs_path(path);
    HANDLE h = ::CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    if (!content.empty()) {
        DWORD written = 0;
        ::WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);  // best-effort
    }
    ::CloseHandle(h);
    return true;
}

}  // namespace lictor::fsx
