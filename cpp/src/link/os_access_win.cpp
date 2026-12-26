// Domain: registry-link
#include "lictor/link/os_access.hpp"

#include <array>
#include <cstddef>
#include <vector>

#include "win_accounts.hpp"

#include <aclapi.h>
#include <sddl.h>

#include "../win_text.hpp"

namespace lictor::win {

std::string sid_text(PSID sid) {
    LPWSTR raw = nullptr;
    if (sid == nullptr || !::ConvertSidToStringSidW(sid, &raw)) return {};
    const LocalMemory hold(raw);
    return narrow(raw);
}

LocalMemory sid_from(const std::string& text) {
    PSID raw = nullptr;
    if (!::ConvertStringSidToSidW(widen(text).c_str(), &raw)) return nullptr;
    return LocalMemory(raw);
}

std::string account_of_token(HANDLE token) {
    DWORD size = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size < sizeof(TOKEN_USER)) return {};
    std::vector<std::byte> buffer(size);
    if (!::GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) return {};
    TOKEN_USER user{};
    ::CopyMemory(&user, buffer.data(), sizeof(user));
    return sid_text(user.User.Sid);
}

}  // namespace lictor::win

namespace lictor::link {

namespace {

constexpr std::size_t kMaxFileBytes = std::size_t{64} * 1024;
constexpr const char* kSystem = "S-1-5-18";
constexpr const char* kAdministrators = "S-1-5-32-544";
constexpr const char* kOwnerRights = "S-1-3-4";

constexpr DWORD kChanges = FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
constexpr DWORD kReads = FILE_READ_DATA | GENERIC_READ;

bool trusted(const std::string& account) { return account == own_account() || account == kSystem || account == kAdministrators; }

// Whether an account that does not count as trusted has one of `rights`.
bool others_have(HANDLE file, DWORD rights) {
    PSID owner = nullptr;
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (::GetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &list, nullptr, &raw) != ERROR_SUCCESS) return true;
    const win::LocalMemory hold(raw);
    // The owner can always change the list. Without a list, everyone has every right.
    if (!trusted(win::sid_text(owner)) || list == nullptr) return true;
    for (DWORD i = 0; i < list->AceCount; ++i) {
        void* entry = nullptr;
        if (!::GetAce(list, i, &entry)) return true;
        ACE_HEADER header{};
        ::CopyMemory(&header, entry, sizeof(header));
        if (header.AceType == ACCESS_DENIED_ACE_TYPE || (header.AceFlags & INHERIT_ONLY_ACE) != 0) continue;
        if (header.AceType != ACCESS_ALLOWED_ACE_TYPE) return true;  // a kind that this does not understand
        ACCESS_MASK mask = 0;
        auto* const bytes = static_cast<std::byte*>(entry);
        ::CopyMemory(&mask, bytes + offsetof(ACCESS_ALLOWED_ACE, Mask), sizeof(mask));
        const std::string account = win::sid_text(bytes + offsetof(ACCESS_ALLOWED_ACE, SidStart));
        if ((mask & rights) != 0 && !trusted(account) && account != kOwnerRights) return true;
    }
    return false;
}

}  // namespace

std::optional<std::string> account_of(const std::string& name) {
    if (name.empty()) return std::nullopt;
    if (const auto sid = win::sid_from(name)) return win::sid_text(sid.get());
    const std::wstring wide = win::widen(name);
    DWORD sid_size = 0;
    DWORD domain_size = 0;
    SID_NAME_USE use{};
    ::LookupAccountNameW(nullptr, wide.c_str(), nullptr, &sid_size, nullptr, &domain_size, &use);
    if (sid_size == 0) return std::nullopt;
    std::vector<std::byte> sid(sid_size);
    std::wstring domain(domain_size, L'\0');
    if (!::LookupAccountNameW(nullptr, wide.c_str(), sid.data(), &sid_size, domain.data(), &domain_size, &use)) return std::nullopt;
    const std::string text = win::sid_text(sid.data());
    return text.empty() ? std::nullopt : std::optional(text);
}

std::string own_account() {
    HANDLE raw = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &raw)) return {};
    const win::Handle token(raw);
    return win::account_of_token(token.get());
}

std::string read_guarded(const std::string& path, Guard guard, const std::string& what) {
    const win::Handle file(::CreateFileW(win::widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (file.get() == INVALID_HANDLE_VALUE || !::GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
        throw LinkError(what + " cannot be read");
    if (others_have(file.get(), guard == Guard::secret ? kChanges | kReads : kChanges))
        throw LinkError(what + (guard == Guard::secret ? " can be read by another account" : " can be changed by another account"));
    std::string out;
    std::array<char, 4096> part{};
    for (;;) {
        DWORD got = 0;
        if (!::ReadFile(file.get(), part.data(), static_cast<DWORD>(part.size()), &got, nullptr)) throw LinkError(what + " cannot be read");
        if (got == 0) break;
        out.append(part.data(), got);
        if (out.size() > kMaxFileBytes) throw LinkError(what + " is too large");
    }
    if (out.empty()) throw LinkError(what + " is empty");
    return out;
}

// By default Windows lets every program of the same logon session read a process, whatever its account:
// one that `runas` or a launcher started shares the session with whoever started it. So say who may.
void seal_process() {
    const std::string me = own_account();
    const std::string rule = "D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;" + me + ")";
    PSECURITY_DESCRIPTOR raw = nullptr;
    HANDLE raw_token = nullptr;
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    TOKEN_DEFAULT_DACL list{};
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(win::widen(rule).c_str(), SDDL_REVISION_1, &raw, nullptr)) throw LinkError("the link cannot guard its own process");
    const win::LocalMemory hold(raw);
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_ADJUST_DEFAULT, &raw_token)) throw LinkError("the link cannot guard its own process");
    const win::Handle token(raw_token);
    const auto guard = [&list](HANDLE object) {
        return ::SetSecurityInfo(object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, list.DefaultDacl, nullptr) == ERROR_SUCCESS;
    };
    // The token's list is what later threads and events get.
    if (!::GetSecurityDescriptorDacl(raw, &present, &list.DefaultDacl, &defaulted) || !present || !guard(::GetCurrentProcess()) || !guard(::GetCurrentThread()) ||
        !::SetTokenInformation(token.get(), TokenDefaultDacl, &list, sizeof(list)))
        throw LinkError("the link cannot guard its own process");
}

}  // namespace lictor::link
