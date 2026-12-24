// Domain: permission-governance
#pragma once
// src/permission-evasion.ts
#include <string>
#include <vector>

#include "lictor/jsutil.hpp"

namespace lictor {

struct EvasionFlag {
    std::string code;
    std::string note;  // 監査ログを読む人向けの一行説明 (日本語)
};

// Bash 相当のコマンド文字列から迂回フラグを列挙する (command が文字列でなければ空)。
std::vector<EvasionFlag> detect_evasion(const Json& command);
std::vector<EvasionFlag> detect_evasion(const std::string& command);

}  // namespace lictor
