// Domain: native-runtime
#pragma once
// UTF-8 <-> UTF-16 for the Win32 wide APIs. Only the Windows build has them.
#include <string>
#include <string_view>

namespace lictor::win {

std::wstring widen(std::string_view s);
// WTF-16 -> UTF-8; a lone surrogate becomes U+FFFD like Node's toString.
std::string narrow(std::wstring_view s);

}  // namespace lictor::win
