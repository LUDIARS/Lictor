// Domain: native-runtime
#include "lictor/process.hpp"

#include <csignal>
#include <filesystem>
#include <map>
#include <stdexcept>

#include "lictor/platform.hpp"
#include "process_detail.hpp"

namespace lictor::proc {

namespace fs = std::filesystem;

bool detail::is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

std::string detail::standard_signal_name(int sig) {
    static const std::map<int, const char*> names = {{SIGINT, "SIGINT"},   {SIGILL, "SIGILL"},   {SIGABRT, "SIGABRT"},
                                                     {SIGFPE, "SIGFPE"},   {SIGSEGV, "SIGSEGV"}, {SIGTERM, "SIGTERM"}};
    const auto it = names.find(sig);
    return it != names.end() ? it->second : std::to_string(sig);
}

std::string run_checked(const std::string& file, const std::vector<std::string>& args, const RunOptions& opts) {
    const RunResult r = run(file, args, opts);
    if (r.error) throw std::runtime_error(*r.error);
    if (r.timed_out) throw std::runtime_error("Command timed out: " + file);
    if (!r.status || *r.status != 0) {
        throw std::runtime_error("Command failed: " + file + " (" +
                                 (r.status ? "exit " + std::to_string(*r.status) : "signal " + std::to_string(r.signal.value_or(0))) +
                                 ")" + (r.err.empty() ? "" : ": " + r.err.substr(0, 400)));
    }
    return r.out;
}

std::optional<std::string> which(const std::string& name, const Env* env_in) {
    const Env env = env_in ? *env_in : current_env();
    const std::vector<std::string> exts = detail::executable_extensions(env);
    auto check = [&](const fs::path& base) -> std::optional<std::string> {
        for (const auto& e : exts) {
            fs::path c = base;
            c += platform::to_fs_path(e);
            if (detail::is_file(c) && detail::is_executable(c)) return platform::from_fs_path(c);
        }
        return std::nullopt;
    };
    const fs::path np = platform::to_fs_path(name);
    if (detail::has_directory_part(name)) return check(np);
    const std::string path = detail::env_get(env, "PATH");
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto k = path.find(detail::kPathListSeparator, start);
        const std::string dir = path.substr(start, k == std::string::npos ? std::string::npos : k - start);
        if (!dir.empty())
            if (auto r = check(platform::to_fs_path(dir) / np)) return r;
        if (k == std::string::npos) break;
        start = k + 1;
    }
    return std::nullopt;
}

}  // namespace lictor::proc
