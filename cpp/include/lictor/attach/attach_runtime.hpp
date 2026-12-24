// Domain: bridge-attach
#pragma once
// src/attach/attach-runtime.ts: model / effort reported to Concordia on attach.
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "lictor/process.hpp"
#include "lictor/provider_runtime_metadata.hpp"

namespace lictor::attach {

std::optional<std::string> valid_model(const std::optional<std::string>& value);
std::optional<std::string> valid_effort(const std::optional<std::string>& value);
// Windows command line -> args (only double quotes and \" are handled).
std::vector<std::string> split_command_line(const std::string& line);
// The pid's command line as args; nullopt when unreadable.
std::optional<std::vector<std::string>> read_process_args(long long pid);

struct AttachRuntimeInput {
    long long claude_pid = 0;
    std::optional<std::string> hook_model;
    proc::Env env;
    std::function<std::optional<std::vector<std::string>>(long long)> read_args;  // default read_process_args
};

ProviderRuntimeMetadata resolve_attach_runtime(const AttachRuntimeInput& input);

}  // namespace lictor::attach
