// Domain: session-coordination
// src/cli.ts — the single lictor entrypoint (C++ port).
#include <cstdio>
#include <exception>
#include <span>
#include <string>
#include <vector>

#include "lictor/ask_question_hook.hpp"
#include "lictor/attach/attach_hook.hpp"
#include "lictor/attach/deliver_hook.hpp"
#include "lictor/attach/run_attached.hpp"
#include "lictor/client.hpp"
#include "lictor/local_agent/index.hpp"
#include "lictor/notification_hook.hpp"
#include "lictor/permission_audit_report.hpp"
#include "lictor/permission_hook.hpp"
#include "lictor/platform.hpp"
#include "lictor/provider.hpp"
#include "lictor/rt.hpp"
#include "lictor/send_file_hook.hpp"
#include "lictor/session_id_hook.hpp"
#include "lictor/version.hpp"
#include "lictor/vestigium.hpp"
#include "lictor/wrap.hpp"
#ifdef LICTOR_WITH_REGISTRY
#include "lictor/process.hpp"
#include "lictor/registry/registry_link.hpp"
#endif

namespace {

const char* const kHelp = R"HELP(lictor — per-session sidecar for agent TUI CLIs (LUDIARS / Li)

Usage:
  lictor claude [args...]              Wrap Claude Code. Skill injection + auto
                                       title + Concordia full integration.
  lictor codex [args...]               Wrap OpenAI Codex CLI. pty + title +
                                       Concordia + skill injection via
                                       ~/.agents/skills/ (per-session prefix).
  lictor gemini [args...]              Wrap Gemini CLI. pty + title + Concordia
                                       (no skill injection — Gemini lacks a
                                       SKILL.md discovery mechanism).
  lictor agy [args...]                 Wrap Antigravity CLI (agy; Gemini 4 Neon
                                       etc.). pty + title + Concordia, no skill
                                       injection. Binary: LICTOR_AGY_BIN > PATH >
                                       %LOCALAPPDATA%/agy/bin/agy.exe.
  lictor grok [args...]                Wrap Grok CLI. pty + title + Concordia.
                                       Binary: LICTOR_GROK_BIN > PATH >
                                       ~/.grok/bin/grok (grok.exe on Windows).
  lictor gemma4-12 [args...]           ローカル LLM (Ollama) の軽量チャット
                                       エージェント (既定モデル gemma4:12b)。会話ログ
                                       永続 + 文脈 compaction + hook。pty + title +
                                       Concordia。LICTOR_LOCAL_MODEL 等で設定可。
                                       旧名 `lictor local` もエイリアスで起動可。

  lictor attach --claude-session-id <id> --claude-pid <pid> --cwd <path>
               [--transcript <path>] [--kind <kind>]
                                       Attach a headless sidecar + Concordia
                                       session to an already-running Claude
                                       Code session (Remote Control / bridge).
                                       Normally started by `lictor cli attach-hook`.
  lictor cli attach-hook               SessionStart hook: attach Lictor to a
                                       bridge session (no-op elsewhere).
  lictor cli attach-deliver <Event>    PostToolUse / UserPromptSubmit / Stop hook:
                                       hand queued Concordia injects to the model.

  lictor cli title <text>              Set the host terminal title (manual override).
  lictor cli title-auto                Drop the manual override; resume auto title.
  lictor cli rename <text>             Inject `/rename <text>` into claude's TUI
                                       — updates the session name visible on
                                       claude.ai/code and the TUI prompt.
  lictor cli meta                      Print this session's meta as JSON.
  lictor cli health                    Ping the sidecar.
  lictor cli version                   Print the running sidecar's lictor version (falls back to the local CLI version when not wrapped).
  lictor cli session                   Print Concordia session id / persona.
  lictor cli chat <channel> <text...>  Post to Concordia chat (author_label
                                       auto-filled from persona).
  lictor cli chat <channel> --text-file <path>
                                       Read strict UTF-8; strip one leading BOM.
                                       Reject empty text; do not mix with text args.
  lictor cli event <kind> [json]       Post a session event to Concordia.
  lictor cli conflicts [repo] [branch] Ask Concordia which other sessions are
                                       touching the same repo/branch.
  lictor cli skill list                List currently-injected skill names.
  lictor cli skill set <name> <file>   Write/overwrite a SKILL.md from a file.
                                       Edits to existing skills hot-reload in
                                       claude; brand-new names need a restart.
  lictor cli skill delete <name>       Remove an injected skill.

  lictor cli task get                  Print this session's relayed task state.
  lictor cli task set [--branch <b>] [--desc <text>]
                                       Declare working branch/task to Concordia
                                       (PATCH session + emit event + refresh
                                       lictor-current-task skill). Branch is
                                       auto-detected if omitted.
  lictor cli implement begin [--cwd <path>] --task <text>
                                       Use the Cc implementation fast path.
                                       Repo, origin, branch, and
                                       project code are resolved automatically.
  lictor cli implement service <code> <start|stop|restart> [--note <text>]
                                       Run Excubitor control with Cc testing
                                       claim/release in one tool request.
  lictor cli implement review          Submit or retry the Revisor local PR.
  lictor cli pr submit [--repo <path>] [--branch <name>]
                                       Submit a local PR without requiring an
                                       implementation-session repository binding.
  lictor cli wt add <repo> <path> <branch>
  lictor cli wt remove <path>
  lictor cli wt prune <repo>
  lictor cli wt link-deps <worktree>
  lictor cli wt branch-remove <repo> <branch>
                                       Create / clean up worktrees through
                                       Structor (it checks preconditions,
                                       refuses with a reason, and audits).
                                       Refusal exits 3; do not retry by hand.
  lictor cli state                     Print live notify/conflict/task state.

  lictor cli slash <cmd> [args...]     Inject `/<cmd> <args>CR` into the wrapped
                                       claude's TUI stdin. cmd must match
                                       ^[a-z][a-z0-9-]{0,40}$ (Claude Code's
                                       slash-command grammar).
  lictor cli {clear|compact|help|cost|export|init|model} [args...]
                                       Shortcuts for the above (just calls
                                       `lictor cli slash <name> ...`).

  lictor cli keys <data>               Inject raw keystrokes into claude's TUI
                                       stdin (C0 controls stripped except
                                       Enter, Tab, Backspace, ESC).
  lictor cli answer <N> [--escape]     Answer an AskUserQuestion picker by
                                       sending (N-1) Down-Arrow + Enter.
                                       --escape sends ESC first.
  lictor cli {enter|down|up|esc}       One-key shortcuts (Enter, Down, Up, ESC).

  lictor cli permission-audit [--date YYYY-MM-DD] [--file <path>]
                                       Summarise the permission audit trail:
                                       what ran without ever asking a human,
                                       which of it matched no settings.json
                                       rule (= allow gaps), and which commands
                                       can slip past prefix rules.

  lictor --help                        Show this help.
  lictor --version | -v                Print lictor version and exit.

Notes:
  - LICTOR_INITIAL_PROMPT_FILE=<absolute path> hands `lictor claude` its first
    request as a launch argument instead of typing it (UTF-8, max 64 KiB).
  - `lictor claude ...` exports LICTOR_PORT, LICTOR_PID, LICTOR_SESSION_ID,
    LICTOR_PERSONA_NAME, LICTOR_ROLE_LABEL into the spawned Claude Code
    process, so any subprocess (Bash tool, hooks, MCP) can reach the sidecar
    at http://127.0.0.1:$LICTOR_PORT.
  - The sidecar's stdout IS the terminal, so OSC escapes injected by lictor
    reach the terminal — bypassing Claude Code's subprocess stdout capture.
  - Concordia integration is best-effort: failures degrade to v0.0 behavior
    (no persona, no auto-stat, no liveness). Set LICTOR_DISABLE_CONCORDIA=1
    to skip Concordia entirely. Default endpoint: 127.0.0.1:11111, override
    with CONCORDIA_HOST / CONCORDIA_PORT.
)HELP";

void out(const std::string& s) { lictor::platform::write_stdout(s); }

int run_main(std::span<const std::string> argv) {
    if (argv.empty() || argv[0] == "--help" || argv[0] == "-h") {
        out(kHelp);
        return 0;
    }
    if (argv[0] == "--version" || argv[0] == "-v") {
        out(std::string(lictor::kLictorName) + " " + lictor::kLictorVersion + "\n");
        return 0;
    }
    const std::string cmd = argv[0];
    const std::vector<std::string> rest(argv.begin() + 1, argv.end());

    if (cmd == "cli") {
        const std::string sub = rest.empty() ? std::string() : rest[0];
        const std::vector<std::string> tail(rest.empty() ? rest.end() : rest.begin() + 1, rest.end());
        // Hooks never require LICTOR_PORT and always exit 0.
        if (sub == "permission-hook") return lictor::run_permission_hook();
        if (sub == "ask-question-hook") return lictor::run_ask_question_hook();
        if (sub == "notification-hook") return lictor::run_notification_hook();
        if (sub == "send-file-hook") return lictor::run_send_file_hook();
        if (sub == "permission-audit") {
            out(lictor::report_permission_audit(tail) + "\n");
            return 0;
        }
        if (sub == "attach-hook") return lictor::attach::run_attach_hook();
        if (sub == "attach-deliver") return lictor::attach::run_deliver_hook(tail);
        if (sub == "session-id-hook") return lictor::run_session_id_hook(tail);
        if (sub == "local-agent") {
            lictor::install_vestigium_best_effort();
            lictor::local_agent::run_local_agent();
            return 0;
        }
        return lictor::run_client(rest);
    }

    if (cmd == "attach") return lictor::attach::run_attached(rest);

    if (const lictor::ProviderConfig* provider = lictor::get_provider(cmd)) {
        lictor::install_vestigium_best_effort();
        lictor::run_wrapped(rest, *provider);
        return 0;
    }

    std::fputs(("lictor: unknown command '" + cmd + "'\n\n").c_str(), stderr);
    std::fputs(kHelp, stderr);
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    lictor::platform::set_binary_stdio();
    const std::vector<std::string> args = lictor::platform::args_utf8(argc, argv);  // argv[1..]
    int code = 1;
    {
        lictor::rt::JsScope js;
        try {
#ifdef LICTOR_WITH_REGISTRY
            lictor::registry::mount_registry(lictor::proc::current_env());
#endif
            code = run_main(args);
        } catch (const std::exception& e) {
            std::fputs((std::string("lictor: ") + e.what() + "\n").c_str(), stderr);
            code = 1;
        } catch (...) {
            std::fputs("lictor: unknown error\n", stderr);
            code = 1;
        }
    }
    lictor::rt::exit_process(code);
}
