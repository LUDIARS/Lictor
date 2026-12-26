// Domain: registry-link
// Named pipes. The caller's account comes from its token, the link's from the owner of the pipe: only
// an account itself (or an administrator) can make something that it owns.
#include "lictor/link/pipe.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <utility>

#include "win_accounts.hpp"

#include <aclapi.h>
#include <sddl.h>

#include "../win_text.hpp"
#include "lictor/link/os_access.hpp"

namespace lictor::link {

namespace {

constexpr DWORD kBufferBytes = DWORD{64} * 1024;
constexpr DWORD kRetryMs = 100;
// Reading and writing, but not FILE_CREATE_PIPE_INSTANCE: a client must not be able to add its own end.
constexpr DWORD kClientRights = FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | READ_CONTROL | SYNCHRONIZE;

std::wstring full_name(const std::string& name) { return L"\\\\.\\pipe\\" + win::widen(name); }

win::Handle new_event() { return win::Handle(::CreateEventW(nullptr, TRUE, FALSE, nullptr)); }

DWORD milliseconds_to(Clock::time_point until) {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count();
    return static_cast<DWORD>(std::clamp<std::int64_t>(left, 0, std::numeric_limits<int>::max()));
}

enum class End { listener, caller };

class PipeStream final : public Stream {
public:
    PipeStream(win::Handle pipe, End end) : pipe_(std::move(pipe)), event_(new_event()), end_(end) {}

    bool read(char* data, std::size_t size, Clock::time_point until) override {
        while (size > 0) {
            OVERLAPPED way{};
            const DWORD part = static_cast<DWORD>(std::min<std::size_t>(size, kBufferBytes));
            const DWORD moved = begin(way) ? finish(way, ::ReadFile(pipe_.get(), data, part, nullptr, &way), until) : 0;
            if (moved == 0) return false;
            data += moved;
            size -= moved;
        }
        return true;
    }

    bool write(std::string_view bytes, Clock::time_point until) override {
        while (!bytes.empty()) {
            OVERLAPPED way{};
            const DWORD part = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), kBufferBytes));
            const DWORD moved = begin(way) ? finish(way, ::WriteFile(pipe_.get(), bytes.data(), part, nullptr, &way), until) : 0;
            if (moved == 0) return false;
            bytes.remove_prefix(moved);
        }
        return true;
    }

    std::string account() override { return end_ == End::listener ? caller() : owner(); }

private:
    bool begin(OVERLAPPED& way) const {
        way.hEvent = event_.get();
        return event_ && ::ResetEvent(event_.get()) != FALSE;
    }
    // The bytes moved; 0 when it failed or came too late.
    DWORD finish(OVERLAPPED& way, BOOL started, Clock::time_point until) const {
        if (!started && ::GetLastError() != ERROR_IO_PENDING) return 0;
        if (::WaitForSingleObject(event_.get(), milliseconds_to(until)) != WAIT_OBJECT_0) ::CancelIoEx(pipe_.get(), &way);
        DWORD moved = 0;
        return ::GetOverlappedResult(pipe_.get(), &way, &moved, TRUE) ? moved : 0;
    }
    std::string caller() const {
        if (!::ImpersonateNamedPipeClient(pipe_.get())) return {};
        HANDLE raw = nullptr;
        const BOOL opened = ::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &raw);
        // Going on as someone else is worse than stopping.
        if (!::RevertToSelf()) std::abort();
        if (!opened) return {};
        const win::Handle token(raw);
        return win::account_of_token(token.get());
    }
    std::string owner() const {
        PSID sid = nullptr;
        PSECURITY_DESCRIPTOR raw = nullptr;
        if (::GetSecurityInfo(pipe_.get(), SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &sid, nullptr, nullptr, nullptr, &raw) != ERROR_SUCCESS) return {};
        const win::LocalMemory hold(raw);
        return win::sid_text(sid);
    }

    win::Handle pipe_;
    win::Handle event_;
    End end_;
};

class PipeListener final : public Listener {
public:
    PipeListener(const std::string& name, const std::string& client) : name_(full_name(name)), stop_(new_event()), connected_(new_event()) {
        if (name.empty() || name.find_first_of("\\/") != std::string::npos) throw LinkError("the link's pipe needs a plain name");
        if (!win::sid_from(client)) throw LinkError("the link's client is not an account");
        const std::string me = own_account();
        const std::string rule = "O:" + me + "D:P(D;;GA;;;NU)(A;;GA;;;" + me + ")(A;;" + hex(kClientRights) + ";;;" + client + ")";
        PSECURITY_DESCRIPTOR raw = nullptr;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(win::widen(rule).c_str(), SDDL_REVISION_1, &raw, nullptr)) throw LinkError("the link cannot guard its pipe");
        rule_.reset(raw);
        // Fails when the name exists already, whoever made it.
        next_ = instance(FILE_FLAG_FIRST_PIPE_INSTANCE);
        if (!next_ || !stop_ || !connected_) throw LinkError("another program already serves this name");
    }

    std::unique_ptr<Stream> accept() override {
        while (::WaitForSingleObject(stop_.get(), 0) == WAIT_TIMEOUT) {
            if (!next_ && !(next_ = instance(0))) {
                ::WaitForSingleObject(stop_.get(), kRetryMs);
                continue;
            }
            if (!wait_for_caller()) continue;
            win::Handle taken = std::move(next_);
            next_ = instance(0);  // before the caller is served: the name never disappears
            return std::make_unique<PipeStream>(std::move(taken), End::listener);
        }
        return nullptr;
    }

    void stop() override { ::SetEvent(stop_.get()); }

private:
    static std::string hex(DWORD value) {
        constexpr std::string_view digits = "0123456789abcdef";
        std::string out;
        for (; value != 0; value >>= 4U) out.insert(out.begin(), digits[value & 0xfU]);
        return "0x" + out;
    }
    win::Handle instance(DWORD first) const {
        SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), rule_.get(), FALSE};
        win::Handle pipe(::CreateNamedPipeW(name_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | first,
                                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES,
                                            kBufferBytes, kBufferBytes, 0, &attributes));
        return pipe.get() == INVALID_HANDLE_VALUE ? win::Handle() : std::move(pipe);
    }
    // False when stopped, or when the caller was gone again (next_ is then given up).
    bool wait_for_caller() {
        OVERLAPPED way{};
        way.hEvent = connected_.get();
        ::ResetEvent(connected_.get());
        if (!::ConnectNamedPipe(next_.get(), &way)) {
            const DWORD error = ::GetLastError();
            if (error == ERROR_PIPE_CONNECTED) return true;
            if (error != ERROR_IO_PENDING) {
                if (!::DisconnectNamedPipe(next_.get())) next_.reset();
                return false;
            }
        }
        const HANDLE both[] = {stop_.get(), connected_.get()};
        const bool stopped = ::WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0 + 1;
        if (stopped) ::CancelIoEx(next_.get(), &way);
        DWORD unused = 0;
        const bool ok = ::GetOverlappedResult(next_.get(), &way, &unused, TRUE) != FALSE;
        if (ok && !stopped) return true;
        // Kept, so that the name never disappears.
        if (!::DisconnectNamedPipe(next_.get())) next_.reset();
        return false;
    }

    std::wstring name_;
    win::LocalMemory rule_;
    win::Handle stop_;
    win::Handle connected_;
    win::Handle next_;
};

}  // namespace

std::string default_pipe_name() { return "lictor-link"; }

std::unique_ptr<Listener> listen_on(const std::string& name, const std::string& client) { return std::make_unique<PipeListener>(name, client); }

std::unique_ptr<Stream> connect_to(const std::string& name, Clock::time_point until) {
    if (name.empty() || name.find_first_of("\\/") != std::string::npos) return nullptr;
    const std::wstring path = full_name(name);
    for (;;) {
        // The link may learn who calls, but not act as the caller.
        win::Handle pipe(::CreateFileW(path.c_str(), kClientRights, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        if (pipe.get() != INVALID_HANDLE_VALUE) return std::make_unique<PipeStream>(std::move(pipe), End::caller);
        const DWORD left = milliseconds_to(until);
        if (::GetLastError() != ERROR_PIPE_BUSY || left == 0) return nullptr;
        ::WaitNamedPipeW(path.c_str(), std::min(left, kRetryMs));
    }
}

}  // namespace lictor::link
