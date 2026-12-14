#pragma once
// Minimal pty host (POSIX forkpty). Windows needs a ConPTY implementation of
// the same interface: CreatePseudoConsole + CreateProcessW with
// PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, and "cmd.exe /d /s /c" to resolve
// claude.cmd, as wrap.ts does through node-pty today.
#include <string>
#include <vector>

namespace lictor {

struct PtyChild {
    int pid = -1;
    int master_fd = -1;
};

PtyChild spawn_in_pty(const std::vector<std::string>& argv, const std::vector<std::string>& extra_env,
                      unsigned short cols, unsigned short rows);
void resize_pty(int master_fd, unsigned short cols, unsigned short rows);
// Exit code the way node-pty reports it to wrap.ts (128 + signal on signal).
int wait_child(int pid);

}  // namespace lictor
