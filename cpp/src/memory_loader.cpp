// Domain: context-injection
// src/memory-loader.ts
#include "lictor/memory_loader.hpp"

#include <algorithm>
#include <cctype>

#include "lictor/jsutil.hpp"
#include "lictor/node_path.hpp"
#include "lictor/platform.hpp"

namespace lictor {

namespace {

// String.prototype.localeCompare (ICU root collation) as far as file names
// need it: case-insensitive first (punctuation < digits < letters), then
// lowercase before uppercase, then code units.
int locale_compare(const std::string& a, const std::string& b) {
    const auto rank = [](unsigned char c) -> int {
        if (c >= 0x80) return 3000 + c;
        if (std::isalpha(c)) return 2000 + std::tolower(c);
        if (std::isdigit(c)) return 1000 + c;
        return c;
    };
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const int ra = rank(static_cast<unsigned char>(a[i]));
        const int rb = rank(static_cast<unsigned char>(b[i]));
        if (ra != rb) return ra < rb ? -1 : 1;
    }
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    for (std::size_t i = 0; i < n; ++i) {
        const bool la = std::islower(static_cast<unsigned char>(a[i])) != 0;
        const bool lb = std::islower(static_cast<unsigned char>(b[i])) != 0;
        if (la != lb) return la ? -1 : 1;
    }
    return a < b ? -1 : (a == b ? 0 : 1);
}

int count_occurrences(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return 0;
    int n = 0;
    std::size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

}  // namespace

std::string cwd_to_project_key(const std::string& cwd) {
    std::string out = cwd;
    for (char& c : out)
        if (c == ':' || c == '\\' || c == '/') c = '-';
    return out;
}

std::string memory_dir_for_cwd(const std::string& cwd) {
    return node_path::native::join({platform::home_dir(), ".claude", "projects", cwd_to_project_key(cwd), "memory"});
}

std::vector<MatchedMemory> find_repo_memories(const std::string& memory_dir, const std::string& repo_leaf, int limit) {
    if (repo_leaf.empty() || !fsx::exists(memory_dir)) return {};
    if (!fsx::is_dir(memory_dir)) return {};
    std::vector<std::string> files;
    for (const auto& f : fsx::list_dir(memory_dir)) {
        if (str::ends_with(f, ".md") && node_path::win32::js_to_lower(f) != "memory.md") files.push_back(f);
    }
    std::sort(files.begin(), files.end());

    const std::string needle = node_path::win32::js_to_lower(repo_leaf);
    std::vector<MatchedMemory> matches;
    for (const auto& f : files) {
        const auto body = fsx::read_text(node_path::native::join({memory_dir, f}));
        if (!body) continue;
        int score = 0;
        if (node_path::win32::js_to_lower(f).find(needle) != std::string::npos) score += 3;
        const int occ = count_occurrences(node_path::win32::js_to_lower(*body), needle);
        if (occ > 0) score += std::min(occ, 3);
        if (score > 0) matches.push_back({f, score, *body});
    }
    std::stable_sort(matches.begin(), matches.end(), [](const MatchedMemory& a, const MatchedMemory& b) {
        if (a.score != b.score) return a.score > b.score;
        return locale_compare(a.filename, b.filename) < 0;
    });
    if (limit < 0) limit = 0;
    if (matches.size() > static_cast<std::size_t>(limit)) matches.resize(static_cast<std::size_t>(limit));
    return matches;
}

std::string render_memory_digest(const std::vector<MatchedMemory>& matches, std::size_t max_bytes) {
    if (matches.empty()) return "";
    std::string acc =
        "Repo-relevant memories matched by the lictor wrapper at session start.\n"
        "These are user notes, not authoritative — verify against current code.\n\n";
    for (std::size_t i = 0; i < matches.size(); ++i) {
        const auto& m = matches[i];
        const std::string block = "## " + m.filename + "\n\n" + str::trim(m.body) + "\n\n---\n\n";
        if (acc.size() + block.size() > max_bytes) {
            acc += "_(" + std::to_string(matches.size() - i) + " more matches omitted for size cap.)_\n";
            break;
        }
        acc += block;
    }
    return acc;
}

std::string repo_leaf_from_cwd(const std::string& cwd) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : cwd) {
        if (c == '\\' || c == '/') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    return parts.empty() ? cwd : parts.back();
}

}  // namespace lictor
