// Domain: test-support
#pragma once
// Programs and files of several accounts, for link_accounts_test.cpp. It needs an administrator.
#include <memory>
#include <string>
#include <vector>

namespace lictor::tests {

// The three accounts of the test. POSIX: numbers that nobody has. Windows: local accounts, made and
// named by link-accounts.ps1.
struct Accounts {
    std::string link;   // runs lictor-link
    std::string app;    // runs Lictor, and whatever Lictor runs
    std::string other;  // somebody else on this PC
};
Accounts test_accounts();
// Empty when this process may act for other accounts; otherwise what is missing.
std::string cannot_run_as();

// A program that runs as another account. Its output goes to a file.
class Program {
public:
    Program() = default;
    virtual ~Program() = default;  // kills it
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    virtual long pid() const = 0;
    // The exit code; -1 when it still runs after `ms`, or was killed.
    virtual int wait(int ms) = 0;
    virtual void kill() = 0;
};
std::unique_ptr<Program> run_as(const std::string& account, const std::vector<std::string>& command, const std::string& output);

enum class Access { owner_only, everyone_reads };
// Hands a file or a folder to an account.
void give(const std::string& path, const std::string& account, Access access);

// What the calling account can do to a running program that belongs to another one: one line each,
// "<what>=open" or "<what>=refused".
std::vector<std::string> try_process(long pid);
std::vector<std::string> try_pipe(const std::string& name);

}  // namespace lictor::tests
