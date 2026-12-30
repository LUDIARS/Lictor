# Lictor — Agent TUI Sidecar & Session Coordinator

Agent TUI CLI (**Claude Code / OpenAI Codex / Ollama**) 間の連携通信を担うセッションコーディネーター。

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License" /></a>
  <a href="https://github.com/LUDIARS/Lictor/actions"><img src="https://github.com/LUDIARS/Lictor/actions/workflows/cpp.yml/badge.svg" alt="CI" /></a>
</p>

---

> **実装は C++ のみ** (`cpp/`)。TypeScript (Node) 版は 2026-12-30 に削除した。
> 実行ファイル 1 つ (`lictor` / `lictor.exe`) で動き、Node も `npm install` も要らない。
> ビルド手順は [cpp/README.md](cpp/README.md)。

Lictor keeps **agent sessions working together** through
[Concordia](https://github.com/LUDIARS/Concordia): it restores delegation links,
observes linked sessions over WebSocket, and routes parent/child instructions,
questions and answers using verified relationships. Actio stores the work;
Lictor maintains the communication while that work proceeds.

Each Lictor instance wraps an agent CLI and also provides terminal titles,
safe TUI input, session metadata and the local control API. These are supporting
interfaces for session collaboration. See `spec/feature/session-collaboration.md`
for the coordination contract and verification boundaries.

LUDIARS short code: **Li**. Default loopback port: ephemeral (registered in
`LICTOR_PORT` env var that `lictor <provider> ...` injects into the child).

## Providers

| Provider              | Command               | Skill injection | Slash/keys/answer | Concordia |
|----------------------|-----------------------|-----------------|--------------------|-----------|
| Claude Code          | `lictor claude [args]`| ✅ (`--add-dir`) | ✅                  | ✅         |
| OpenAI Codex CLI     | `lictor codex [args]` | ❌ (no SKILL.md disco) | ✅                  | ✅         |
| Antigravity CLI (agy) | `lictor agy [args]`  | ❌ (no SKILL.md disco) | ✅ (inject 単発書き、TUI 実挙動は未検証) | ✅ (`antigravity-cli`) |
| Local LLM (Ollama)   | `lictor gemma4-12`    | ❌ (built-in agent)   | ✅                  | ✅         |
| Grok CLI             | `lictor grok [args]` | ❌ (native discovery) | ✅ (two-step inject) | ✅ (`grok-cli`) |

`lictor agy` wraps the Antigravity CLI (used for Gemini 4 models such as
`gemini-4-neon`). The binary resolves as `LICTOR_AGY_BIN` > `PATH` >
`%LOCALAPPDATA%/agy/bin/agy.exe` (installer default, often missing from the
PATH of processes started before the install). Concordia-connected sessions read
the bound agy SQLite transcript to relay accepted prompts, tool names, and assistant
answers. This reader requires Node.js 22.13 or newer. Lictor uses a private CLI
log to identify the conversation. An explicit `--log-file` disables the relay for
that launch. See [the transcript relay spec](spec/feature/transcript-relay.md#agy-sqlite-reader).

`lictor grok [args...]` wraps Grok CLI. Binary lookup tries `LICTOR_GROK_BIN`,
then `PATH`, then `%USERPROFILE%/.grok/bin/grok.exe` on Windows or
`~/.grok/bin/grok` on POSIX. Grok discovers skills and commands under `.grok/`,
`.agents/`, and `.claude/`. Lictor sends injected text and Enter in two steps.
Transcript relay and session pinning are unsupported for Grok.

A caller that starts a session with a first request sets
`LICTOR_INITIAL_PROMPT_FILE=<absolute path>`. `lictor claude` then passes it as a
launch argument instead of typing it; the other providers ignore it and rely on
the caller's inject. See [the spec](spec/feature/initial-prompt-launch-arg.md).

Claude/Codex/Gemini/agy/Grok share the title/Concordia/session-meta/pty surface; only the
skill-injection paths differ. Codex's own `--add-dir` widens the writable
sandbox but doesn't trigger skill scanning, so `/v1/skill` returns 503 for
Codex sessions.

### Codex App Server transport

`lictor codex` uses Codex App Server by default. Lictor creates the thread
first, binds the returned thread ID to the Concordia transcript, and then
starts the interactive CLI with `codex resume <thread-id>`. This avoids
guessing the session from the newest rollout file when multiple Codex or
delegation sessions start at the same time. Existing Codex ChatGPT OAuth
authentication is reused, including subscription-based accounts.

Set `LICTOR_CODEX_TRANSPORT=legacy` only as an explicit rollback. Lictor does
not silently fall back to legacy discovery after an App Server failure.

| Variable | Default | Effect |
|---|---:|---|
| `LICTOR_CODEX_TRANSPORT` | `app-server` | `app-server` or explicit rollback `legacy` |
| `LICTOR_CODEX_SANDBOX` | unset | Sandbox chosen by Concordia: `read-only`, `workspace-write` or `danger-full-access` (also approval `never`). When set, the `node_repl` MCP from `config.toml` is disabled because it does not inherit `LICTOR_PORT`. Unset keeps the user's Codex config |
| `LICTOR_CODEX_APP_SERVER_REQUEST_TIMEOUT_MS` | `30000` | JSON-RPC request timeout |
| `LICTOR_CODEX_APP_SERVER_TURN_TIMEOUT_MS` | `14400000` | Delegation turn timeout |
| `LICTOR_TRANSCRIPT_RELAY_TIMEOUT_MS` | `5000` | Concordia transcript write timeout |
| `LICTOR_TRANSCRIPT_RELAY_RETRIES` | `3` | Transient transcript write retries |

`lictor gemma4-12` (旧名 `lictor local` も alias で可) is different: it wraps
**Famulus** (`@ludiars/famulus`, `famulus run`), a separate local-LLM spawner
CLI, instead of a cloud agent. Famulus is a light stand-in for the codex shell
when you just want a **context-keeping local LLM session** (no tool-use /
file-editing): conversation-log persistence (resumable JSONL), context-size
**compaction**, and lifecycle **hooks**. It talks to a local
OpenAI-compatible endpoint (Ollama, default `http://127.0.0.1:11434/v1`, model
`gemma4:12b`).

> Famulus is **not** a Lictor dependency — install it separately on each
> machine. By default Lictor spawns `famulus` from `PATH`; if it lives
> elsewhere, point Lictor at it with **`LICTOR_FAMULUS_BIN`** (full path or
> alternate name). Famulus' own runtime is configured via `LICTOR_LOCAL_*` env.
> Design: `spec/local-llm-agent.md`.

## Why

Claude Code captures the stdout of its own subprocesses (Bash tool, hooks,
MCP). Any OSC escape sequence (`\e]0;TITLE\a`) printed by a subprocess is
absorbed by Claude Code's renderer and never reaches the terminal. Likewise
Win32 `SetConsoleTitle` from a subprocess writes into the private pty Claude
allocates for that command. The well-known consequence (anthropics/claude-code
#15802, #18326, #20441) is that you cannot change the terminal title from
inside a running Claude Code session.

`lictor` works around this by being the **parent** of `claude`: its own
`process.stdout` is the real terminal pty, so OSC sequences emitted from
`lictor` reach Windows Terminal / iTerm2 / Alacritty / etc. directly.
Subprocesses inside Claude Code talk to `lictor` over a loopback HTTP sidecar,
and `lictor` does the actual escape-sequence write.

On top of that, v0.1 also registers the wrapped session with Concordia,
gets back a persona, drives an auto-generated title from the persona +
repo + branch + dirty/unpushed marks, runs the 10-minute /stat polling
that used to live in per-session hooks, and proxies chat/event/conflicts
calls so hooks don't have to know the Concordia URL.

Since v0.3 lictor spawns claude inside a pty it controls (ConPTY on Windows, forkpty elsewhere),
which lets the sidecar inject keystrokes into claude's TUI input — used
today by `POST /v1/rename` to type `/rename <text>\r` on the user's behalf
so the session name visible on claude.ai/code can be set from a hook or CLI
without the user touching the keyboard.

## Quick start

```sh
# Wrap claude. Everything else (TTY, args, exit code, signals) is passed through.
lictor claude

# Print the lictor version (works from any context, no wrapped session needed).
lictor --version
lictor -v

# From inside the resulting Claude Code session, in a Bash tool / hook:
curl -s -X POST -H 'content-type: application/json' \
  -d '{"text":"[Cr] 認証 502 デバッグ"}' \
  "http://127.0.0.1:${LICTOR_PORT}/v1/title"

# Or via the bundled CLI shortcut (also reads LICTOR_PORT):
lictor cli title "[Cr] 認証 502 デバッグ"
lictor cli title-auto                 # drop manual override, resume auto title
lictor cli rename "[Cr] 認証 502 デバッグ"  # types /rename ... into claude
lictor cli meta                       # PID / cwd / WT_SESSION / persona
lictor cli session                    # Concordia session id + persona JSON
lictor cli chat team "デプロイ前確認" # author_label auto-filled from persona
lictor cli chat team --text-file ./report.txt # UTF-8 の複数行本文
lictor cli event branch.created '{"branch":"feat/x"}'
lictor cli conflicts                  # other sessions on the same repo
lictor cli implement begin --task "Fix review workflow"
lictor cli implement review           # submit or retry through Cc/Revisor
lictor cli wt remove <path>           # clean up a merged worktree through Structor
lictor cli pr submit [--repo <path>] [--branch <name>]
```

`pr submit` が結果不明を返した場合は、表示された checkout とブランチを使って
Concordia の PR 一覧で受付を照合してください。
[PR 提出結果の照合](spec/feature/pr-submit-diagnostic.md)

## Sidecar API (loopback only)

この PC のプログラムからの要求だけを受けます。`Origin` ヘッダーの付いた要求と、`Host` が `127.0.0.1`・`localhost`
以外の要求は 403 (`origin_not_allowed`・`host_not_allowed`) で断ります。`lictor cli`・hook・`curl` はそのまま使えます。

チャットの複数行本文は UTF-8 ファイルを作成し、`lictor cli chat team --text-file ./report.txt`
で送信できます。先頭 BOM は 1 個除去し、改行・引用符・残りの空白を保持します。
本文の位置引数との併用、余分な引数、不正 UTF-8、読取失敗、空または空白のみの本文は
送信前に終了コード 2 と固定エラーで拒否します。エラーに本文やファイルパスは含めません。
従来の `lictor cli chat team "本文"` も使えます。配送の自動再送は行いません。

| Method | Path                       | Body / params                          | Effect |
|--------|----------------------------|----------------------------------------|--------|
| GET    | `/v1/health`               | —                                      | `{"ok":true}` |
| GET    | `/api/health`              | —                                      | `{"ok":true,"service":"lictor","version":"<semver>"}` — LUDIARS のサービスに共通の形 (AIFormat RULE_SRE §2) |
| GET    | `/v1/version`              | —                                      | `{"name":"lictor","version":"<semver>"}` — version of the lictor binary running this sidecar (which can differ from the `lictor` on PATH if several builds are installed) |
| GET    | `/v1/meta`                 | —                                      | Session meta + persona JSON |
| GET    | `/v1/concordia/session`    | —                                      | `{session_id, persona, role_label, concordia_enabled, discord}` — `discord` = held Discord channel ids (session + meta) |
| GET    | `/v1/pending-tasks/stat-collect/<task_id>` | —                         | `{instructions}` for a retained periodic status request in this sidecar, or 404 |
| POST   | `/v1/title`                | `{"text":"<title>"}`                   | Emit OSC 0 + set manual override |
| POST   | `/v1/title/auto`           | —                                      | Drop manual override + reset title (auto resumes next stat cycle) |
| POST   | `/v1/rename`               | `{"text":"<title>"}`                   | Inject `/rename <text>\r` into claude's TUI stdin (503 if not wrapping a real session) |
| POST   | `/v1/slash`                | `{cmd, args?}`                         | Generalized slash injection — sends `/<cmd> <args>\r`. `cmd` regex: `^[a-z][a-z0-9-]{0,40}$`. |
| POST   | `/v1/keys`                 | `{data}`                               | Raw keystroke injection (C0 controls stripped except `\t \n \r \b ESC`; Ctrl-C dropped to prevent accidental session kill) |
| POST   | `/v1/answer`               | `{choice, escape_first?}`              | Send `(choice-1)` Down-Arrow + Enter to answer an `AskUserQuestion` picker. `choice` 1-based, 1–50. |
| POST   | `/v1/chat`                 | `{channel, text, author_label?, in_reply_to?, scope?}` | Proxy to Concordia /v1/chat; stamps authoritative `session_id` + resolves held `discord_channel_id`; auto-fills `author_label` (anti-crosstalk — see `Concordia/spec/discord-lictor-relay.md`) |
| POST   | `/v1/report`               | `{monologue, role?}`                   | 既存の日報に独白を追記（一般の完了報告ではない）。上流404かつ `report_not_found` の場合のみ404と同じ固定コードを返す。`session_id` はsidecarが付与 |
| POST   | `/v1/event`                | `{kind, payload?, ts?}`                | Proxy to Concordia /v1/sessions/:id/event |
| GET    | `/v1/conflicts`            | `?repo=<path>&branch=<name>`           | Proxy to Concordia /v1/monitor/conflicts (excludes self) |
| GET    | `/v1/skill`                | —                                      | List injected skill names + the dir claude scans |
| POST   | `/v1/skill`                | `{name, content}`                      | Write/overwrite a SKILL.md (live-reloaded by claude) |
| DELETE | `/v1/skill/<name>`         | —                                      | Remove an injected skill |
| GET    | `/v1/lictor/task`          | —                                      | Current task state `{branch, desc, updatedAt}` |
| POST   | `/v1/lictor/task`          | `{branch?, desc?}`                     | PATCH Concordia session + emit event + refresh `lictor-current-task` skill |
| GET    | `/v1/lictor/state`         | —                                      | `{notify, conflict, task}` snapshot for dashboards |
| GET    | `/v1/collaboration` | — | Cc-owned parent/child links, latest peer progress, observed questions and connection/sync health |
| POST   | `/v1/collaboration/message` | `{run_id,text}` | Relationship-scoped parent instruction or child question/message; acceptance is not delivery acknowledgement |
| POST   | `/v1/collaboration/answer` | `{run_id,question_id,text}` or `{run_id,question_id,answer_index}` | Parent answer through Cc's existing question lifecycle (index is zero-based); never automatic approval |
| POST   | `/v1/implementation-tools/bind` | `{cwd, task}`                       | Resolve repo/origin/branch/project code and update existing Cc session binding in one request; safe Cc rejection stays 409, unknown result is 502 (see spec/feature/implementation-bind.md) |
| POST   | `/v1/implementation-tools/service` | `{service_code, action, note?}`  | Run Cc testing claim → Excubitor control → release in one request |
| POST   | `/v1/implementation-tools/review` | —                                  | Submit or retry this session's Revisor local PR |
| POST   | `/v1/pr/submit`              | `{repo_path, branch?}`                 | Submit a local PR for the supplied repository without requiring an implementation-session repository binding; `branch`, when provided, must be non-empty |
| POST   | `/v1/delegation/invoke`      | Concordia delegation invoke JSON       | Proxy to Concordia `POST /v1/delegation/invoke`; stamps `parent_session_id` and attaches in-memory `x-concordia-session-id` / `x-concordia-session-secret` (503 if Concordia unregistered) |
| POST   | `/v1/cloud-work/runs`        | Concordia cloud-work run JSON          | Proxy to Concordia `POST /v1/cloud-work/runs`; stamps `session_id` and attaches in-memory session secret headers (503 if Concordia unregistered) |
| POST   | `/v1/taskflow/tasks`         | Concordia taskflow task JSON           | Proxy to Concordia `POST /v1/taskflow/tasks`; stamps `session_id` and attaches in-memory session secret headers (503 if Concordia unregistered) |
| POST   | `/v1/worktree`               | `{op, repo?, path?, branch?, worktree?}` | Run a Structor worktree operation (`add` / `remove` / `prune` / `link-deps` / `branch-remove`). Absolute paths only. 200 done, 409 refused (reason in `error.code`), 400 bad request, 502 error, 503 Structor missing. See `spec/feature/structor-worktree.md` |
| GET    | `/v1/transcript`           | `?limit=N&raw=0\|1`                     | Read the wrapped agent's recent transcript (Claude / Codex JSONL). `limit` 1–500 (default 50). `raw=1` returns parsed JSONL objects, else slim `lineToFrame` frames. Returns `{path, available, total_lines, returned, frames\|lines}`. 503 when transcript-tail is inactive (no Concordia / no pty). |
| POST   | `/v1/repin`                | —                                      | Re-pin the transcript relay **without `/clear`**: releases the current (dead/rotated) JSONL claim and re-discovers the live transcript via claim-guarded mtime. Recovers a stalled relay (e.g. after Concordia restarts severed the binding). Returns `{ok, path}` (200 on rebind, 409 if no fresh transcript found). 503 when transcript-tail is inactive. Called by Concordia's re-pin Reaction-Workflow or an operator. |
| POST   | `/v1/internal/permission-check` | `{tool_name, tool_input?, permission_mode?, guard_result?}` | PreToolUse hook bridge. Records the attempted call and returns `{deferred:true}` in **every** permission mode — it never emits a decision, so Claude Code stays authoritative and no card is posted here. PreToolUse runs before Claude evaluates its rules, so deciding here would gate calls settings.json already allows. |
| POST   | `/v1/internal/notification` | `{message, cwd?, claude_session_id?}` | Notification hook bridge — the only reliable signal that Claude actually stopped for a human. Posts a permission card to Concordia only for permission-waiting messages (idle nudges are dropped), correlating with the most recent PreToolUse observation. Returns `{ok, kind, matched, posted, request_id}`. |
| POST   | `/v1/internal/permission-response` | `{request_id, decision, reason?}` | Answer a permission request by injecting a fixed key sequence into the open TUI dialog (`{ok:true, via:"keystroke"}`). Cards expire 10 minutes after posting so a late answer cannot key an unrelated dialog. |
| POST   | `/v1/internal/force-exit`  | `{ "immediate"?: bool }`               | Terminate the wrapped AI process. Called by Concordia after session DELETE. **Default is graceful**: waits until the transcript has been idle (`LICTOR_SESSION_END_IDLE_KILL_MS`, default 5 min) so `session-end`'s log save isn't truncated mid-write, with a hard cap (`LICTOR_SESSION_END_MAX_WAIT_MS`, default 30 min). `{"immediate":true}` kills now (SIGTERM). 503 only if sidecar is not wrapping a pty (e.g. smoke harness). |

All requests must originate from `127.0.0.1` / `::1`. The port is bound on
`127.0.0.1:0` (ephemeral) and exported as `$LICTOR_PORT` to the wrapped
`claude` process. Body cap: 64 KiB. Title length cap: 200 chars (C0 / DEL
stripped first).

## Env vars injected into the child

| Var | Description |
|-----|-------------|
| `LICTOR_PORT`           | Loopback port of this session's sidecar |
| `LICTOR_PID`            | PID of the lictor wrapper |
| `LICTOR_SESSION_START`  | ISO timestamp when the wrapper started |
| `LICTOR_SESSION_ID`     | Concordia session id (when registration succeeded) |
| `LICTOR_PERSONA_NAME`   | Persona `name` (role kind, e.g. `深掘り型`) |
| `LICTOR_ROLE_LABEL`     | Convenience: server-supplied `role_label` |
| `CONCORDIA_SESSION_ID`  | Same as `LICTOR_SESSION_ID`; kept for compatibility with existing Concordia hooks |
| `LICTOR_TRANSCRIPT_FILE` | Absolute path of the pinned transcript JSONL — set only when the session-id was pinned (Concordia on, or `LICTOR_PIN_TRANSCRIPT=1`). Lets the wrapped CLI read its own session usage/tokens (e.g. Discutere worker-pool cost回収) |

## Env vars Lictor reads

| Var | Default | Effect |
|-----|---------|--------|
| `CONCORDIA_HOST`             | `127.0.0.1` | Where Concordia listens |
| `CONCORDIA_PORT`             | `11111`     | Concordia backend port (Concordia が spawn 時に注入。 env 無し起動時のみ既定が効く) |
| `CONCORDIA_SPAWN_ID`         | (unset)     | Unique id stamped by Concordia on an interactive spawn. Returned as session metadata so Concordia can target the mandatory initial project-identification inject. |
| `CONCORDIA_SPAWN_CWD_MODE`   | (unset)     | `provided` when the caller selected a project cwd, otherwise `omitted`. Accepted only together with `CONCORDIA_SPAWN_ID`. |
| `LICTOR_DISABLE_CONCORDIA`   | (unset)     | Set to `1` to skip Concordia registration entirely (v0.0 behavior) |
| `LICTOR_ATTACH`              | (unset)     | `0` disables bridge attach; `1` attaches regardless of `CLAUDE_CODE_ENVIRONMENT_KIND` |
| `LICTOR_ATTACH_KINDS`        | `bridge`    | Comma-separated `CLAUDE_CODE_ENVIRONMENT_KIND` values that `lictor cli attach-hook` attaches to |
| `LICTOR_STRUCTOR_BIN`        | `%LOCALAPPDATA%\Structor\bin\structor.exe` (Windows) | Structor executable used by `/v1/worktree` and `lictor cli wt` |
| `LICTOR_NATIVE_HOOKS`        | unset (this exe)            | Absolute path to another `lictor` build to run the injected hooks (`permission-hook` / `ask-question-hook` / `notification-hook` / `send-file-hook` / `session-id-hook`) from. Unset: the hooks call the running executable itself. Kept from the TS → C++ migration (`spec/plan/2026-12-13-cpp-migration.md`) |
| `LICTOR_PIN_TRANSCRIPT`      | (unset)     | Set to `1` to pin the session-id (`--session-id`) and export `LICTOR_TRANSCRIPT_FILE` to the child even when Concordia is disabled. For headless workers that need to read their own transcript |
| `LICTOR_INITIAL_PROMPT_FILE` | (unset) | Absolute path of a UTF-8 file (max 64 KiB) holding the first request. Lictor copies it into the session dir (`<workspace>/.lictor/sessions/<id>/`) and, for claude, appends `-- "次のファイルを読み、その依頼に従ってください: <copy>"` to the launch args instead of typing the text; a matching first inject is then dropped. Other providers or a failed check launch as before and post `lictor.initial_prompt.fallback`. Not inherited by the child. See DESIGN "Initial prompt as a launch argument" |
| `CONCORDIA_DELEGATION_PROMPT_FILE` | (unset) | Set by Concordia `/v1/delegation/invoke` to a rendered prompt file. Lictor reads it and pastes+submits it into the wrapped CLI once the TUI is up (delegation auto-inject) |
| `LICTOR_DELEGATION_INJECT_DELAY_MS` | `2500` | Delay after first pty output before the delegation prompt is injected (lets the TUI finish drawing) |
| `LICTOR_DEBUG`               | (unset)     | Set to `1` to print degradation reasons (e.g. Vestigium failed to load) as a single stderr line. Only the provider wrappers and `cli local-agent` load Vestigium, so short-lived `lictor cli ...` prints nothing either way. Off by default so hook paths stay clean |
| `LICTOR_SUBMIT_WATCHDOG_MS`  | `2000`      | After a relay text inject (`submitInject`), silently retry `\r` at this interval until a `user` frame appears (bracketed-paste fallback). `0` disables. See DESIGN "Submit watchdog" |
| `LICTOR_SUBMIT_WATCHDOG_MAX_RETRIES` | `5` | Upper bound on forced `\r` retries per inject. When reached without a `user` frame the watchdog stops and posts a `lictor.inject.unsubmitted` session event to Concordia (best-effort) |
| `LICTOR_STARTUP_INJECT_SETTLE_MS` | `1500` | Concordia injects that arrive before the TUI is ready are held; once ready, wait this long before releasing them. See DESIGN "Startup inject hold" |
| `LICTOR_STARTUP_INJECT_NOTIFY_MS` | `30000` | If injects are still held after this long, post one `lictor.inject.held_startup` session event (includes a detected startup dialog such as `mcp-server-approval`) |

### Following `/clear` (transcript re-pin)

For session-pin providers (claude), `/clear` rotates to a new session-id /
JSONL while the tail stays pinned to the old one — so the transcript relay goes
quiet. Lictor injects a **SessionStart hook** (`lictor cli session-id-hook`) that
records the current claude `session_id` to
`<stateDir>/claude-session-<lictorId>.txt`; `transcript-tail` polls it and
re-pins to the new JSONL on rotation. Deterministic (no mtime guessing), so the
anti-crosstalk pin invariant is preserved. See DESIGN "Following `/clear`".

### harness-guard injection

When a claude session is wrapped, Lictor walks up from the session cwd looking
for `.claude/hooks/harness-guard.mjs` (it lives at the workspace root, so any
repo under it resolves the same file). If found, Lictor adds it as a
`PreToolUse(Bash)` hook in the session `--settings`, so every spawned/delegated
session blocks HARNESS §4 landmines (`git reset --hard`, SQLite `cp`, `gh pr
merge` from a worktree, `rm -rf …backup`) before they run. No env or config —
it's automatic when the workspace ships the hook. Not found ⇒ the usual two
hooks only. Claude-only (the `--settings` path is not portable to Codex/Gemini).

### Remote Control sessions (bridge attach)

Sessions that Remote Control (`claude rc`) starts on this PC run headless
(`claude --print --sdk-url …`, `CLAUDE_CODE_ENVIRONMENT_KIND=bridge`) and never
pass through `lictor claude`. Registering `lictor cli attach-hook` as a
SessionStart hook starts a detached, pty-less `lictor attach` for those sessions:
sidecar + Concordia registration + live-state loop, tied to the claude pid.
`lictor cli` finds the sidecar from `CLAUDE_CODE_SESSION_ID` when `LICTOR_PORT`
is absent. The attached Lictor exchanges messages with the session's LLM
through files only (no pty writes, no console tricks): Concordia injects are
written to `<workspace>/.lictor/attached/<claude-session-id>/inbox/*.json`, and
`lictor cli attach-deliver <Event>` (PostToolUse / UserPromptSubmit / Stop)
moves them to `delivered/` and hands them to the model. See
[the spec](spec/feature/bridge-session-attach.md) for the hook settings and limits.

## Concordia integration

When `lictor claude ...` starts, it:

1. Registers a new Concordia session (`POST /v1/sessions` with a generated
   `lictor-<uuid>` id), capturing `repo_path = cwd`, current git `branch`,
   `host`, and metadata (wt_session, pid, ...).
2. Opens a WebSocket to `ws://<concordia>/ws?session=<id>` for liveness —
   Concordia treats an active WS as the heartbeat substitute, so Lictor
   doesn't have to POST heartbeats. The same socket carries Concordia's
   events for the whole session. Injects and answers that arrive before the
   wrapper can handle them are held and released in order; one that has to be
   discarded (queue full, held over 120 s, session ending, no pty, handler
   error) is posted as a `lictor.inject.dropped` session event with a reason
   and no body. See [the spec](spec/feature/session-event-hold.md).
3. Computes an **auto title** from `(persona, repo leaf, branch, dirty,
   unpushed)` and emits it as the initial OSC. Auto title refreshes every
   stat cycle. A `POST /v1/title` from a hook sets a manual override that
   suppresses auto until `POST /v1/title/auto` clears it.
4. Every 10 minutes, gathers a `RepoStat` (branch, dirty counts, unpushed
   commits, last commit subject) and `POST /v1/stat/<id>` to Concordia.
   This replaces the per-session `/stat` polling that previously lived in
   user-managed hooks.
5. On exit, closes the WS, calls `DELETE /v1/sessions/<id>` for a clean
   shutdown, and resets the terminal title.

If Concordia is unreachable at startup, Lictor logs a one-line warning and
degrades to v0.0 behavior (title set/get/meta still work; chat/event/
conflicts return 503).

## Skill injection (v0.2)

On startup Lictor creates a per-session directory
`<workspace>/.lictor/sessions/<id>/.claude/skills/`, seeds it with the skills
listed below, and prepends `--add-dir <sessionDir>` to the spawned
`claude` so the directory is scanned at boot. Nothing is created under the
user's home.

The workspace is `LUDIARS_ROOT`, `CONCORDIA_WORKSPACE_ROOT`,
`EXCUBITOR_ARS_ROOT` or `ARS_ROOT` (first one set), else the cwd ancestor with
`.claude/hooks/harness-guard.mjs`. It must be outside the user's home. Without a
usable workspace the session starts with no session dir (no skills, no Lictor
hooks). If the workspace root is not trusted in claude's config, `--add-dir` is
omitted (no skills) rather than showing the trust prompt. Both cases post a
`lictor.session_dir.unavailable` event. See
[the spec](spec/feature/session-dir-location.md).

| Skill name                | Source                                                    |
|--------------------------|-----------------------------------------------------------|
| `lictor-persona`         | Concordia's `persona.skill_template` for the assigned role |
| `lictor-session-context` | Top 3 memory files under `~/.claude/projects/<cwd>/memory/` whose filename or body mentions the cwd's repo leaf |

On exit the whole session dir is removed — no clutter in `~/.claude/skills/`.

### Mid-session updates

`POST /v1/skill { name, content }` overwrites an existing SKILL.md, which
claude's file watcher reloads live. Adding a **brand-new** skill name
mid-session writes the file but claude needs a restart to discover it;
the v0.2 docs note this. CLI shortcut:

```sh
lictor cli skill list
lictor cli skill set my-skill ./my-skill.md
lictor cli skill delete my-skill
```

### Constraints

- Skill names: `^[a-z][a-z0-9-]{0,63}$` (kebab-case). Anything else 400s.
- Per-skill body cap: 32 KiB. Skills are loaded into every claude turn,
  so we don't let one balloon the context.
- Memory digest: capped at 8 KiB total, top 3 files. Index `MEMORY.md` is
  skipped (already loaded by claude on its own).

## Migration from raw Concordia hooks

Existing hooks that call Concordia directly (`curl http://127.0.0.1:11111/...`)
keep working in lictor-wrapped sessions, but they're now redundant:

| Old hook                          | New hook                                    |
|----------------------------------|---------------------------------------------|
| Session register                 | (handled by lictor at wrapper start)        |
| Heartbeat / stat polling cron    | (handled by lictor's 10-min cron)           |
| Chat curl with manual author_label | `lictor cli chat <channel> <text>` / `<channel> --text-file <path>` |
| Conflicts check before `git checkout -b` | `lictor cli conflicts`              |

For sessions NOT launched via `lictor claude` (e.g. raw `claude` invocations),
the old hooks remain the only path. We recommend switching launchers (shell
alias, Windows Terminal profile command) to `lictor claude` and removing the
old hook entries after one stable week.

## Local test server

The TypeScript local test server (`tests/local-server.mjs`) was removed with the
TypeScript version. The C++ tests (`ctest`, `cpp/tests/`) cover the sidecar
routes against an in-process sidecar.

## v0.4 — bidirectional Concordia loop

v0.1 was outbound only (register / chat / stat). v0.4 closes the loop by
reacting to Concordia state and relaying changes back automatically:

- **WS event reactor** — incoming WS broadcasts drive short-lived title
  marks (`[!]` for chat from another session) and force-refresh the
  title on `conflict_detected`.
- **Remote inject** — Concordia `session.inject` events whose
  `target_session_id` matches this session are sanitized
  (`sanitizeKeySeq`) and written to the pty with a trailing `\r`, landing
  in the wrapped claude as user-typed input. Three drivers share the
  Concordia API: Web UI form, other Claude sessions, external scripts.
- **60s poll loop** — when Concordia is reachable:
  - `lictor-pending-tasks` skill is rewritten from `/v1/sessions/<id>/pending-tasks`
  - `lictor-conflicts` skill + title `⚠N` prefix from `/v1/monitor/conflicts`
  - branch poll detects `git checkout -b`, PATCHes Concordia + emits
    `lictor.task.changed` event + refreshes `lictor-current-task` skill
- **Live session-state skill** — every 10-min stat cycle also overwrites
  `lictor-session-state` (current branch / dirty / unpushed snapshot).
- **Task declaration** — `lictor cli task set --branch <b> --desc <text>`
  for explicit task description (auto branch detection covers the rest).
  Seeded `lictor-task-protocol` skill tells the wrapped claude to call it.
  `lictor cli task set --repo <checkout> --branch <b> [--desc <text>]` adds
  another checkout registration (Cc `PATCH /v1/sessions/:id/working-targets`)
  without changing the primary one — the command Cc's task-branch gate
  suggests when it denies an action in an unregistered checkout.
  The path must be an existing git checkout (otherwise exit 2); without
  `--branch`, that checkout's current branch is registered. `--desc` takes
  every remaining word, so put `--repo` / `--branch` before it.
  `lictor cli task set --help` prints the usage.
- **Implementation fast paths** — `lictor cli implement begin --task <text>`
  batches project-code lookup and git binding; service and review commands batch
  their existing Cc/Ex/Rv operations. No session-level workflow state is added,
  so one session may handle multiple implementations.
- **Session-end report** — `DELETE /v1/sessions/<id>`'s `report` field is
  now printed to stderr on exit.

## Status

- v0.7 — Provider abstraction; `lictor codex [args]` added (skill injection cleanly disabled for Codex pre-Agent-Skills; re-enabled in v0.5 cont. via `~/.agents/skills/`). Merged on top of v0.5+v0.6 main work (fs-rpc, permission-hook, transcript-tail).
- v0.6 — Tool permission proxy: PreToolUse hook bridge writes a session-scoped `--settings` file so claude defers ASK decisions to Concordia's Web UI (PR-D).
- v0.5 — `transcript-tail` relays Claude's session JSONL to Concordia (PR-C). `filesystem-rpc` adds cwd-confined read/list/grep (PR-E). `transcript-frame` ingest (PR-F).
- v0.4.2 — `lictor_port` published into Concordia session metadata after sidecar bind (PR-B).
- v0.4.1 — `session.inject` reactor handles remote instructions from Concordia (Web UI / other sessions / scripts → ptyWriter as user input).
- v0.4 — Bidirectional Concordia loop (WS reactor + 60s poll for tasks/conflicts/branch + session-state skill + end report) + generalized slash/keys/answer pty injection.
- v0.3 — pty-wrapped claude (node-pty) + `/v1/rename` keystroke injection + `lictor cli rename`.
- v0.2 — Skill injection (persona + repo-relevant memories) via `--add-dir`.
- v0.1 — Concordia integration + auto title + stat cron + chat/event/conflicts proxies.
- v0.0 — title set/reset, meta GET, health.

Install from source (C++). See [cpp/README.md](cpp/README.md) for the full build
(Portus and Lorica are required; Windows uses clang-cl + Ninja with a static CRT).

```sh
git clone https://github.com/LUDIARS/Lictor.git
cmake -S Lictor/cpp -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPORTUS_SOURCE_DIR=<Portus>/cpp -DCMAKE_PREFIX_PATH=<Lorica install prefix>
cmake --build build
# put build/lictor-cpp(.exe) on PATH as `lictor` (`lictor.exe` on Windows)
```

## License

MIT
