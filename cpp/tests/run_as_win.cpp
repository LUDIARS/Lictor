// Domain: test-support
#include "run_as.hpp"

#include <stdexcept>

#include "../src/link/win_accounts.hpp"

#include <aclapi.h>
#include <sddl.h>

#include "../src/win_text.hpp"
#include "lictor/link/os_access.hpp"
#include "lictor/platform.hpp"

namespace lictor::tests {

namespace {

constexpr const char* kPasswordEnv = "LICTOR_TEST_PASSWORD";

std::string setting(const char* key) { return platform::getenv_utf8(key).value_or(""); }

std::string tried(const std::string& what, bool open) { return what + (open ? "=open" : "=refused"); }

class Child final : public Program {
public:
    explicit Child(const PROCESS_INFORMATION& info) : process_(info.hProcess), pid_(static_cast<long>(info.dwProcessId)) { ::CloseHandle(info.hThread); }
    ~Child() override { kill(); }
    long pid() const override { return pid_; }
    int wait(int ms) override {
        if (killed_ || ::WaitForSingleObject(process_.get(), static_cast<DWORD>(ms)) != WAIT_OBJECT_0) return -1;
        DWORD code = 0;
        ::GetExitCodeProcess(process_.get(), &code);
        return static_cast<int>(code);
    }
    void kill() override {
        if (killed_ || ::WaitForSingleObject(process_.get(), 0) == WAIT_OBJECT_0) return;
        killed_ = true;
        ::TerminateProcess(process_.get(), 1);
        ::WaitForSingleObject(process_.get(), INFINITE);
    }

private:
    win::Handle process_;
    long pid_;
    bool killed_ = false;
};

// Quoted for CommandLineToArgvW. The test passes no quotes and no trailing backslashes.
std::wstring command_line(const std::vector<std::string>& command) {
    std::wstring out;
    for (const auto& part : command) out += (out.empty() ? L"\"" : L" \"") + win::widen(part) + L"\"";
    return out;
}

std::string sid_of(const std::string& account) {
    const auto sid = link::account_of(account);
    if (!sid) throw std::runtime_error("no such test account");
    return *sid;
}

}  // namespace

Accounts test_accounts() { return {.link = setting("LICTOR_TEST_LINK_USER"), .app = setting("LICTOR_TEST_APP_USER"), .other = setting("LICTOR_TEST_OTHER_USER")}; }

std::string cannot_run_as() {
    const auto all = test_accounts();
    return all.link.empty() || all.app.empty() || all.other.empty() || setting(kPasswordEnv).empty() ? "link-accounts.ps1 has to start it" : "";
}

std::unique_ptr<Program> run_as(const std::string& account, const std::vector<std::string>& command, const std::string& output) {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const win::Handle out(::CreateFileW(win::widen(output).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (out.get() == INVALID_HANDLE_VALUE) throw std::runtime_error("no output file");
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = out.get();
    start.hStdError = out.get();
    PROCESS_INFORMATION info{};
    std::wstring line = command_line(command);
    const std::wstring folder = win::widen(command.front().substr(0, command.front().find_last_of("\\/")));
    if (!::CreateProcessWithLogonW(win::widen(account).c_str(), L".", win::widen(setting(kPasswordEnv)).c_str(), 0, nullptr, line.data(), CREATE_NO_WINDOW, nullptr, folder.c_str(), &start, &info))
        throw std::runtime_error("cannot run a program as " + account + ": " + std::to_string(::GetLastError()));
    return std::make_unique<Child>(info);
}

void give(const std::string& path, const std::string& account, Access access) {
    const bool folder = (::GetFileAttributesW(win::widen(path).c_str()) & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const std::string flags = folder ? "OICI" : "";
    std::string rule = "O:BAD:P(A;" + flags + ";FA;;;SY)(A;" + flags + ";FA;;;BA)(A;" + flags + ";FA;;;" + sid_of(account) + ")";
    if (access == Access::everyone_reads) rule += "(A;" + flags + ";FRFX;;;BU)";
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(win::widen(rule).c_str(), SDDL_REVISION_1, &raw, nullptr)) throw std::runtime_error("a wrong rule");
    const win::LocalMemory hold(raw);
    if (!::SetFileSecurityW(win::widen(path).c_str(), OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, raw)) throw std::runtime_error("cannot give a file");
}

std::vector<std::string> try_process(long pid) {
    const auto opens = [pid](DWORD rights) { return win::Handle(::OpenProcess(rights, FALSE, static_cast<DWORD>(pid))) != nullptr; };
    return {tried("memory", opens(PROCESS_VM_READ)), tried("writing memory", opens(PROCESS_VM_WRITE | PROCESS_VM_OPERATION)), tried("open files", opens(PROCESS_DUP_HANDLE)),
            tried("a thread in it", opens(PROCESS_CREATE_THREAD)), tried("changing its rights", opens(WRITE_DAC)), tried("ending it", opens(PROCESS_TERMINATE))};
}

std::vector<std::string> try_pipe(const std::string& name) {
    const std::wstring path = L"\\\\.\\pipe\\" + win::widen(name);
    const win::Handle own_end(::CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, nullptr));
    const win::Handle rights(::CreateFileW(path.c_str(), WRITE_DAC, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    return {tried("an own end of the pipe", own_end.get() != INVALID_HANDLE_VALUE), tried("the pipe's rights", rights.get() != INVALID_HANDLE_VALUE)};
}

}  // namespace lictor::tests
