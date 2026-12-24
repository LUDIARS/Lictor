// Domain: native-runtime
#include "win_text.hpp"

#include <windows.h>

#include "lictor/numeric.hpp"

namespace lictor::win {

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int len = checked_narrow<int>(s.size());
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), len, nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), len, out.data(), n);
    return out;
}

std::string narrow(std::wstring_view s) {
    if (s.empty()) return {};
    const int len = checked_narrow<int>(s.size());
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, s.data(), len, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, s.data(), len, out.data(), n, nullptr, nullptr);
    return out;
}

}  // namespace lictor::win
