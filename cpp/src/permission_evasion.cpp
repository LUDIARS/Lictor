// Domain: permission-governance
// src/permission-evasion.ts
#include "lictor/permission_evasion.hpp"

#include <regex>

namespace lictor {

namespace {

struct EvasionRule {
    const char* code;
    const char* note;
    std::regex pattern;
};

const std::vector<EvasionRule>& rules() {
    static const std::vector<EvasionRule> r = [] {
        using std::regex;
        const auto ecma = regex::ECMAScript;
        std::vector<EvasionRule> v;
        v.push_back({"shell-wrapper", "シェルを一段挟むため prefix 規則の対象がずれる",
                     regex(R"((^|\s)(bash|sh|zsh|cmd(\.exe)?|powershell(\.exe)?|pwsh)\s+(-c|\/c|-Command)\b)",
                           ecma | regex::icase)});
        v.push_back({"chained", "複数コマンドの連結 — 後段が規則に載っていない可能性がある",
                     regex(R"((&&|\|\||;|\s\|\s))", ecma)});
        v.push_back({"substitution", "コマンド置換で実行内容が静的に読めない", regex(R"(\$\(|`)", ecma)});
        v.push_back({"eval", "eval / xargs 経由の間接実行", regex(R"((^|\s)(eval|xargs)\b)", ecma)});
        v.push_back({"env-prefix", "環境変数代入が先頭にあり prefix 一致が外れる",
                     regex(R"(^\s*[A-Za-z_][A-Za-z0-9_]*=)", ecma)});
        v.push_back({"path-qualified", "パス修飾された実行ファイル — コマンド名の規則に当たらない",
                     regex(R"((^|\s)(\.{1,2}\/|[A-Za-z]:[\\/])\S*(node|npm|npx|python|git)\b)", ecma | regex::icase)});
        return v;
    }();
    return r;
}

}  // namespace

std::vector<EvasionFlag> detect_evasion(const std::string& command) {
    std::vector<EvasionFlag> flags;
    if (str::trim(command).empty()) return flags;
    for (const auto& rule : rules()) {
        if (std::regex_search(command, rule.pattern)) flags.push_back({rule.code, rule.note});
    }
    return flags;
}

std::vector<EvasionFlag> detect_evasion(const Json& command) {
    if (!command.is_string()) return {};
    return detect_evasion(command.as_string());
}

}  // namespace lictor
