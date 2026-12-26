// Domain: context-injection
// src/initial-prompt.ts
#include "lictor/initial_prompt.hpp"

#include <algorithm>

#include "lictor/delegation_inject.hpp"
#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"

namespace lictor {

namespace np = node_path::native;

namespace {

constexpr const char* kInstructionPrefix = "次のファイルを読み、その依頼に従ってください: ";

// new TextDecoder("utf-8", { fatal: true }): strict UTF-8, leading BOM dropped.
std::optional<std::string> decode_utf8_fatal(const std::string& bytes) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): char を符号なしのバイトとして読む (§C2.5)
    const auto* s = reinterpret_cast<const unsigned char*>(bytes.data());
    const std::size_t n = bytes.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char c = s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        std::size_t len = 0;
        unsigned char lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c == 0xE0) len = 3, lo = 0xA0;
        else if (c >= 0xE1 && c <= 0xEC) len = 3;
        else if (c == 0xED) len = 3, hi = 0x9F;
        else if (c >= 0xEE && c <= 0xEF) len = 3;
        else if (c == 0xF0) len = 4, lo = 0x90;
        else if (c >= 0xF1 && c <= 0xF3) len = 4;
        else if (c == 0xF4) len = 4, hi = 0x8F;
        else return std::nullopt;
        if (i + len > n) return std::nullopt;
        if (s[i + 1] < lo || s[i + 1] > hi) return std::nullopt;
        for (std::size_t k = 2; k < len; ++k)
            if (s[i + k] < 0x80 || s[i + k] > 0xBF) return std::nullopt;
        i += len;
    }
    if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) return bytes.substr(3);
    return bytes;
}

struct SourceRead {
    bool ok = false;
    std::string text;
    InitialPromptFallbackReason reason;
};

SourceRead fail(const char* reason) {
    SourceRead r;
    r.reason = reason;
    return r;
}

SourceRead read_source(const std::string& path) {
    if (!np::is_absolute(path)) return fail("path-not-absolute");
    std::string bytes;
    try {
        if (!fsx::exists(path)) return fail("file-not-found");
        if (!fsx::is_file(path)) return fail("not-a-file");
        const auto size = fsx::file_size(path);
        if (!size) return fail("file-unreadable");
        if (*size > kMaxInitialPromptBytes) return fail("file-too-large");
        const auto read = fsx::read_bytes(path);
        if (!read) return fail("file-unreadable");
        bytes = *read;
    } catch (...) {
        return fail("file-unreadable");
    }
    if (bytes.size() > kMaxInitialPromptBytes) return fail("file-too-large");
    const auto decoded = decode_utf8_fatal(bytes);
    if (!decoded) return fail("invalid-utf8");
    const std::string text = normalize_prompt_text(*decoded);
    if (text.empty()) return fail("empty");
    SourceRead r;
    r.ok = true;
    r.text = text;
    return r;
}

}  // namespace

std::string normalize_prompt_text(const std::string& raw) { return str::trim(sanitize_delegation_prompt(raw)); }

std::optional<std::string> initial_prompt_source_path(const proc::Env& env) {
    const auto it = env.find(kInitialPromptEnv);
    if (it == env.end()) return std::nullopt;
    std::string stripped;
    for (char ch : it->second) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c <= 0x1F || c == 0x7F) continue;
        stripped += ch;
    }
    std::string path = str::trim(stripped);
    if (path.empty()) return std::nullopt;
    return path;
}

std::optional<std::string> read_initial_prompt(const proc::Env& env) {
    const auto path = initial_prompt_source_path(env);
    if (!path) return std::nullopt;
    auto source = read_source(*path);
    return source.ok ? std::optional(std::move(source.text)) : std::nullopt;
}

InitialPromptPlan plan_initial_prompt(const PlanInitialPromptInput& input) {
    InitialPromptPlan plan;
    const auto source_path = initial_prompt_source_path(input.env);
    if (!source_path) return plan;  // none
    const auto fallback = [](const std::string& reason) {
        InitialPromptPlan p;
        p.kind = InitialPromptPlanKind::Fallback;
        p.reason = reason;
        return p;
    };
    if (!input.provider || !input.provider->initial_prompt_args) return fallback("provider-unsupported");
    if (!input.session_dir || input.session_dir->empty()) return fallback("session-dir-missing");
    if (std::find(input.user_args.begin(), input.user_args.end(), "--") != input.user_args.end())
        return fallback("args-already-end-options");

    const auto source = read_source(*source_path);
    if (!source.ok) return fallback(source.reason);

    const std::string staged_path = np::join({*input.session_dir, kInitialPromptFilename});
    if (staged_path.find_first_of("\"%\r\n") != std::string::npos) return fallback("unsafe-session-path");
    try {
        fsx::write_text(staged_path, source.text);
    } catch (...) {
        return fallback("stage-failed");
    }
    plan.kind = InitialPromptPlanKind::Argument;
    plan.args = input.provider->initial_prompt_args(std::string(kInstructionPrefix) + staged_path);
    plan.text = source.text;
    plan.staged_path = staged_path;
    return plan;
}

}  // namespace lictor
