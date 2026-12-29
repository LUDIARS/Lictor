// Domain: test-support
#include "run_as.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <thread>

#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lictor/numeric.hpp"

namespace lictor::tests {

namespace {

class Child final : public Program {
public:
    explicit Child(pid_t pid) : pid_(pid) {}
    ~Child() override { end(); }
    long pid() const override { return pid_; }
    int wait(int ms) override {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (!done_) {
            int status = 0;
            if (::waitpid(pid_, &status, WNOHANG) == pid_) {
                done_ = true;
                code_ = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            } else if (std::chrono::steady_clock::now() >= until) {
                return -1;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        return code_;
    }
    void kill() override { end(); }

private:
    void end() {
        if (done_) return;
        ::kill(pid_, SIGKILL);
        int status = 0;
        ::waitpid(pid_, &status, 0);
        done_ = true;
        code_ = -1;
    }

    pid_t pid_;
    bool done_ = false;
    int code_ = -1;
};

std::string tried(const std::string& what, bool open) { return what + (open ? "=open" : "=refused"); }

bool reads(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ::close(fd);
    return true;
}

uid_t uid_of(const std::string& account) {
    const auto id = lictor::parse_int<uid_t>(account);
    if (!id) throw std::runtime_error("not an account number: " + account);
    return *id;
}

}  // namespace

Accounts test_accounts() { return {.link = "61001", .app = "61002", .other = "61003"}; }

std::string cannot_run_as() { return ::geteuid() == 0 ? "" : "it has to run as root"; }

std::unique_ptr<Program> run_as(const std::string& account, const std::vector<std::string>& command, const std::string& output) {
    const auto id = uid_of(account);
    std::vector<char*> argv;
    argv.reserve(command.size() + 1);
    for (const auto& part : command) argv.push_back(const_cast<char*>(part.c_str()));  // NOLINT(cppcoreguidelines-pro-type-const-cast): execv takes char* and does not write to it (§C2.5)
    argv.push_back(nullptr);
    const int out = ::open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (out < 0) throw std::runtime_error("no output file");
    const pid_t pid = ::fork();
    if (pid < 0) throw std::runtime_error("cannot fork");
    if (pid == 0) {
        if (::dup2(out, STDOUT_FILENO) < 0 || ::dup2(out, STDERR_FILENO) < 0 || ::setgroups(0, nullptr) != 0 || ::setgid(id) != 0 || ::setuid(id) != 0 || ::chdir("/") != 0) ::_exit(126);
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(out);
    return std::make_unique<Child>(pid);
}

void give(const std::string& path, const std::string& account, Access access) {
    const auto id = uid_of(account);
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0) throw std::runtime_error("nothing to give");
    const mode_t own = S_ISDIR(status.st_mode) ? S_IRWXU : S_IRUSR | S_IWUSR;
    const mode_t others = S_ISDIR(status.st_mode) ? S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH : S_IRGRP | S_IROTH;
    if (::chown(path.c_str(), id, id) != 0 || ::chmod(path.c_str(), access == Access::owner_only ? own : own | others) != 0) throw std::runtime_error("cannot give a file");
}

std::vector<std::string> try_process(long pid) {
    const std::string proc = "/proc/" + std::to_string(pid);
    std::vector<std::string> out{tried("memory", reads(proc + "/mem")), tried("environment", reads(proc + "/environ"))};
    DIR* open_files = ::opendir((proc + "/fd").c_str());
    out.push_back(tried("open files", open_files != nullptr));
    if (open_files) ::closedir(open_files);
    const bool attached = ::ptrace(PTRACE_ATTACH, static_cast<pid_t>(pid), nullptr, nullptr) == 0;
    out.push_back(tried("debugger", attached));
    if (attached) ::ptrace(PTRACE_DETACH, static_cast<pid_t>(pid), nullptr, nullptr);
    out.push_back(tried("signal", ::kill(static_cast<pid_t>(pid), 0) == 0));
    return out;
}

std::vector<std::string> try_pipe(const std::string& name) {
    return {tried("taking the pipe away", ::unlink(name.c_str()) == 0 || ::rename(name.c_str(), (name + "x").c_str()) == 0)};
}

}  // namespace lictor::tests
