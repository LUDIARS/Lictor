// Domain: registry-link
#pragma once
// SIDs as text and as bytes, for the Windows halves of the link.
#include <memory>
#include <optional>
#include <string>

#include <windows.h>

namespace lictor::win {

struct HandleClose {
    using pointer = HANDLE;
    void operator()(HANDLE handle) const noexcept {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) ::CloseHandle(handle);
    }
};
using Handle = std::unique_ptr<void, HandleClose>;

struct LocalRelease {
    void operator()(void* memory) const noexcept { ::LocalFree(memory); }
};
using LocalMemory = std::unique_ptr<void, LocalRelease>;

// Empty when it is not a SID.
std::string sid_text(PSID sid);
// Points into the returned memory; null when the text is not a SID.
LocalMemory sid_from(const std::string& text);
// The account of a token; empty when it cannot be read.
std::string account_of_token(HANDLE token);

}  // namespace lictor::win
