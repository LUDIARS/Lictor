// Domain: context-injection
#pragma once
// src/memory-loader.ts
#include <span>
#include <string>
#include <vector>

namespace lictor {

struct MatchedMemory {
    std::string filename;
    int score = 0;
    std::string body;
};

// cwd.replace(/[:\\/]/g, "-")
std::string cwd_to_project_key(const std::string& cwd);
std::string memory_dir_for_cwd(const std::string& cwd);
std::vector<MatchedMemory> find_repo_memories(const std::string& memory_dir, const std::string& repo_leaf, int limit = 3);
std::string render_memory_digest(std::span<const MatchedMemory> matches, std::size_t max_bytes = 8 * 1024);
std::string repo_leaf_from_cwd(const std::string& cwd);

}  // namespace lictor
