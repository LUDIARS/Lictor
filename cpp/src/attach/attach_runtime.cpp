// Domain: bridge-attach
// src/attach/attach-runtime.ts
#include "lictor/attach/attach_runtime.hpp"

#include <regex>

#include "lictor/jsutil.hpp"
#include "lictor/text.hpp"

namespace lictor::attach {

namespace {

[[maybe_unused]] constexpr int kCommandLineTimeoutMs = 5'000;

// JS /\s/ (WhiteSpace + LineTerminator).
bool js_space(char32_t c) {
    switch (c) {
        case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680:
        case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
            return true;
        default:
            return c >= 0x2000 && c <= 0x200A;
    }
}

}  // namespace

std::optional<std::string> valid_model(const std::optional<std::string>& value) {
    // runtime-model-effort.md の model と同じ形 (context-window 接尾辞 `[1m]` 等も許す)。
    static const std::regex re(R"(^[A-Za-z0-9][A-Za-z0-9._:[\]-]{0,99}$)", std::regex::ECMAScript);
    if (!value) return std::nullopt;
    const std::string t = str::trim(*value);
    return std::regex_search(t, re) ? std::optional<std::string>(t) : std::nullopt;
}

std::optional<std::string> valid_effort(const std::optional<std::string>& value) {
    if (!value) return std::nullopt;
    const std::string t = str::trim(*value);
    if (t == "low" || t == "medium" || t == "high" || t == "xhigh" || t == "max") return t;
    return std::nullopt;
}

std::vector<std::string> split_command_line(const std::string& line_utf8) {
    const std::u32string line = decode_utf8_lossy(line_utf8);
    std::vector<std::string> args;
    std::u32string current;
    bool quoted = false;
    bool started = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char32_t ch = line[i];
        if (ch == U'\\' && i + 1 < line.size() && line[i + 1] == U'"') {
            current += U'"';
            started = true;
            i += 1;
        } else if (ch == U'"') {
            quoted = !quoted;
            started = true;
        } else if (!quoted && js_space(ch)) {
            if (started) args.push_back(encode_utf8(current));
            current.clear();
            started = false;
        } else {
            current += ch;
            started = true;
        }
    }
    if (started) args.push_back(encode_utf8(current));
    return args;
}

std::optional<std::vector<std::string>> read_process_args(long long pid) {
    try {
#ifdef _WIN32
        proc::RunOptions o;
        o.timeout_ms = kCommandLineTimeoutMs;
        const std::string line = str::trim(proc::run_checked(
            "powershell.exe",
            {"-NoProfile", "-NonInteractive", "-Command",
             "(Get-CimInstance Win32_Process -Filter \"ProcessId=" + std::to_string(pid) + "\").CommandLine"},
            o));
        if (line.empty()) return std::nullopt;
        return split_command_line(line);
#elif defined(__linux__)
        const auto raw = fsx::read_text("/proc/" + std::to_string(pid) + "/cmdline");
        if (!raw || raw->empty()) return std::nullopt;
        std::vector<std::string> out;
        for (auto& a : str::split(*raw, std::string_view("\0", 1))) {
            if (!a.empty()) out.push_back(std::move(a));
        }
        return out;
#else
        proc::RunOptions o;
        o.timeout_ms = kCommandLineTimeoutMs;
        const std::string line = str::trim(proc::run_checked("ps", {"-o", "args=", "-p", std::to_string(pid)}, o));
        if (line.empty()) return std::nullopt;
        return split_command_line(line);
#endif
    } catch (...) {
        return std::nullopt;
    }
}

ProviderRuntimeMetadata resolve_attach_runtime(const AttachRuntimeInput& input) {
    const auto read = input.read_args ? input.read_args(input.claude_pid) : read_process_args(input.claude_pid);
    const std::vector<std::string> args = read.value_or(std::vector<std::string>{});
    // 先頭は実行ファイル。 provider 引数として解釈するのは 2 番目以降。
    const std::vector<std::string> rest = args.size() > 1 ? std::vector<std::string>(args.begin() + 1, args.end())
                                                          : std::vector<std::string>{};
    const ProviderRuntimeMetadata from_args = provider_runtime_metadata("claude", rest);
    auto model = valid_model(input.hook_model);
    if (!model) model = valid_model(from_args.model);
    auto effort = valid_effort(from_args.effort);
    if (!effort) {
        const auto it = input.env.find("CLAUDE_EFFORT");
        effort = valid_effort(it == input.env.end() ? std::nullopt : std::optional<std::string>(it->second));
    }
    ProviderRuntimeMetadata out;
    out.model = model;
    out.effort = effort;
    out.effort_first = false;  // { model?, effort? }
    return out;
}

}  // namespace lictor::attach
