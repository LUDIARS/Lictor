// Domain: session-coordination
#pragma once
// The steps of the implementation tools and of the end of the session (spec/interface/sidecar-work.md,
// session.shutdown.run in sidecar-session.md).
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "lictor/concordia.hpp"
#include "lictor/service_operation.hpp"
#include "lictor/session_shutdown.hpp"
#include "lictor/sidecar_chains.hpp"
#include "lictor/structor/structor_runner.hpp"

namespace lictor {

ChainWork binding_write_chain(std::shared_ptr<ConcordiaClient> concordia, std::string session_id, std::string cwd, std::string task);
ChainWork service_operate_chain(std::shared_ptr<ConcordiaClient> concordia, std::string excubitor_url, ServiceOperation operation,
                                ServiceOperationTimes times = {});
ChainWork review_submit_chain(std::shared_ptr<ConcordiaClient> concordia, std::string session_id);
ChainWork pr_submit_chain(std::shared_ptr<ConcordiaClient> concordia, std::string session_id, std::string repo_path,
                          std::optional<std::string> branch);
ChainWork worktree_operate_chain(std::string op, std::function<structor::StructorOutcome()> operate);
ChainWork session_shutdown_chain(std::shared_ptr<SessionShutdown> shutdown, ShutdownRequest request);

}  // namespace lictor
