// Domain: bridge-attach
#pragma once
// src/attach/attach-reactor.ts: Concordia events while attached go to the mailbox.
#include <functional>
#include <string>

#include "lictor/attach/attach_mailbox.hpp"
#include "lictor/sidecar_context.hpp"

namespace lictor::attach {

std::function<void(const Json&)> create_attach_dispatch(std::shared_ptr<SidecarContext> ctx, MailboxPaths mailbox,
                                                        std::function<void(const std::string&)> log);

}  // namespace lictor::attach
