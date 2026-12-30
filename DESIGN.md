# Lictor — Design Notes

> 2026-12-30: 実装は C++ のみ (`cpp/`)。本文の `src/*.ts` は TS 版の名前で、対応する C++ のファイルは [cpp/PORTING.md](cpp/PORTING.md) を見る。

Implementation binding relay: [LI-BIND-01](spec/feature/implementation-bind.md)
keeps Cc as the state owner and preserves safe rejection versus unknown-result
semantics across the sidecar. It does not retry writes automatically.

Session secret & owner stamp (`actio:ac7a1717-06f5-43c6-b291-168cd44fb1e1`):
on startup Lictor consumes `CONCORDIA_OWNER_STAMP` (≥ 32 chars) from `process.env`
case-insensitively before spawning any child process and sends it as
`x-concordia-owner-stamp` only on direct terminal `POST /v1/sessions`
registrations (never when `concordia_spawn_id` is set). Any `session_secret`
returned by `POST /v1/sessions` stays in private memory inside `ConcordiaClient`
and is attached as `x-concordia-session-id` + `x-concordia-session-secret` to
subsequent Concordia requests (including sidecar proxies `/v1/delegation/invoke`,
`/v1/cloud-work/runs`, and `/v1/taskflow/tasks`), never written to disk, logs,
HTTP responses, or child environments.

## Problem statement

Claude Code's TUI captures subprocess stdout. Any OSC escape sequence emitted
by a hook, the Bash tool, or an MCP server is absorbed by Claude Code's
renderer and never reaches the host terminal. The same is true of Win32
`SetConsoleTitle` calls from a child process: on Windows, Claude Code
allocates a private pty per Bash invocation, so `SetConsoleTitleW` writes
into that detached pty.

Concrete consequence: multiple concurrent Claude Code sessions in Windows
Terminal tabs are indistinguishable in the taskbar / Alt-Tab. Operators
mis-edit `main` in the wrong repo because the tab title is just "✻ Claude
Code" everywhere.

Anthropic tracks this as a feature request (#15802, #18326, #20441,
#25789, #14343 ...). No native solution shipped as of 2026-05.

A secondary problem (v0.1): every Claude session needs to register with
Concordia and run periodic /stat polling. Doing this via per-session
PostToolUse / Stop hooks is fragile — the registration races the Bash
tool's first command, and the polling is just a glorified setInterval the
hook can't actually run between Claude turns.

## Architecture (v0.3)

```
┌────────────────────┐
│  Windows Terminal  │
│   (pty endpoint)   │
└──────────┬─────────┘
           │ pty (real stdin/stdout/stderr)
           ▼
┌──────────────────────────────────────────────────────────┐
│  lictor wrapper (Node 22+, this repo)                    │
│  ├─ process.stdout → the real pty                        │
│  ├─ child = pty.spawn('claude', { node-pty })            │
│  ├─ stdin (raw) → pty.write   /   pty.onData → stdout    │
│  ├─ ctx.ptyWriter → /v1/rename keystroke injection       │
│  ├─ HTTP sidecar on 127.0.0.1:<ephemeral>                │
│  ├─ Concordia session registered + WS liveness           │
│  ├─ 10-min stat cron → POST /v1/stat/<id>                │
│  └─ auto-title cycle (persona + repo + branch + marks)   │
└──────────┬───────────────────────────────────────────────┘
           │ node-pty ConPTY/forkpty + env injection                 ┌──────────────────────────────────┐
           ▼                                                          │ Concordia (127.0.0.1:11111)      │
┌─────────────────────────────────────────┐                          │ ┌──────────────────────────────┐ │
│  claude (Claude Code TUI)               │                          │ │ /v1/sessions  (register)     │ │
│   $LICTOR_PORT, $LICTOR_SESSION_ID,     │                          │ │ /ws?session=  (liveness)     │ │
│   $LICTOR_PERSONA_NAME, etc. in env     │                          │ │ /v1/stat/:id   (10-min cron) │ │
└──────────┬──────────────────────────────┘                          │ │ /v1/chat       (proxied)     │ │
           │ Bash tool / hook / MCP spawns                            │ │ /v1/sessions/:id/event       │ │
           ▼                                                          │ │ /v1/monitor/conflicts        │ │
┌─────────────────────────────────────────┐                          │ └──────────────────────────────┘ │
│  hook subprocess                        │                          └────────────▲─────────────────────┘
│  curl http://127.0.0.1:$LICTOR_PORT/    │                                       │
│       v1/title  -d ...                  │                                       │
│       v1/chat   -d ...                  │ ─── proxied by lictor sidecar ────────┘
│       v1/event  -d ...                  │
│  GET  /v1/conflicts                     │
└─────────────────────────────────────────┘
                │
                ▼  (HTTP loopback, NOT through claude's stdout)
        lictor sidecar handles:
          /v1/title         → process.stdout.write(OSC) → real pty → terminal
          /v1/chat,/event,
          /v1/conflicts     → forwarded to Concordia, response relayed back
```

Key invariant: `lictor`'s own `process.stdout` is connected to the real
terminal pty. That is the **only** thing in the diagram with that property.
Hooks reach it out-of-band over loopback, not through claude.

## Why HTTP loopback (not named pipes, not signals, not stdin injection)

- **Portability** — HTTP-over-TCP loopback works identically on
  Windows / macOS / Linux without platform-specific socket paths.
- **Symmetry with Concordia** — Concordia is already HTTP, so the proxy
  path is trivial (`fetch` in, `fetch` out).
- **Hook ergonomics** — `curl` is everywhere; named pipes need different
  tools per OS.
- **Cost** — single Node `http.createServer`, no native dep.

Sidecar binds `127.0.0.1:0` (ephemeral). Concurrent lictor instances in
sibling Windows Terminal tabs never collide; each session gets its own port
and exports it as `$LICTOR_PORT`.

A truncated periodic status request points to the wrapper's own sidecar for
its full instructions. The sidecar reads a bounded in-memory cache of
delivered instructions, so a lookup does not consume the Concordia queue.

Loopback hardening: per-handler check rejects any request whose
`remoteAddress` isn't `127.0.0.1` / `::1` / `::ffff:127.0.0.1`. Belt-and-
braces alongside the explicit `listen(0, '127.0.0.1', ...)` bind.

## Why pty.spawn (revised in v0.3)

v0.0–v0.2 used `child_process.spawn('claude', { stdio: 'inherit' })` and
explicitly avoided `node-pty`: claude's stdin/stdout were the real terminal
pty fds, lictor's job was just emitting OSC sequences alongside, and a
native dep would have hurt the "drop-in wrapper" property.

v0.3 changes the trade. The sidecar now needs to inject keystrokes into
claude's TUI input — `/v1/rename` types `/rename <text>\r` on the user's
behalf so the session name on claude.ai/code can be set without the user
touching the keyboard. With `stdio: 'inherit'`, lictor has no handle to
write to claude's stdin (the fd is owned by the kernel/terminal). The
only way to push bytes in is to be the pty master.

So v0.3:
- `pty.spawn('claude', ...)` via `node-pty@^1.1` (prebuilds for
  Win/macOS/Linux ship in the npm tarball — no `node-gyp` build step).
- `pty.onData(data => process.stdout.write(data))` — claude output to real
  terminal.
- `process.stdin` set to raw mode, `data` events forwarded to `pty.write`.
  In raw mode the kernel does not synthesize SIGINT from Ctrl-C; the byte
  is forwarded verbatim and claude's TUI (or its inner line discipline)
  interprets it.
- `process.stdout.on('resize')` → `pty.resize(cols, rows)` so the TUI
  relayouts when the terminal is resized.
- On Windows, the executable is `cmd.exe /d /s /c claude ...` because
  ConPTY's CreateProcessW doesn't auto-resolve `.cmd` extensions and
  `claude` ships as `claude.cmd` in npm global bin.

The cost we accepted: one prebuilt native dep (`node-pty`), a small chance
of ConPTY edge cases on older Windows, and slightly more complex shutdown
(restoring stdin raw-mode in cleanup). The benefit: any sidecar endpoint
can now drive claude's TUI as if the user typed it.

## Concordia integration details

### Registration

`POST /v1/sessions` with a Lictor-generated `lictor-<uuid>` id. Payload
captures repo_path / branch / host / pid / wt_session. Response includes
`persona` (assigned by Concordia) and `session.metadata.role_label`.

### Liveness via WebSocket

Lictor also owns a relationship-aware collaboration view (`SessionCollaboration`).
The enrolled socket carries Cc run changes and linked peers' lifecycle/messages;
it is not only a liveness or management-command relay. On hello/reconnect, the
view restores delegation relationships and recent progress with bounded reads.
It never opens a socket claiming a peer's identity. Cc owns the run relationship
and Actio owns task status. See `spec/feature/session-collaboration.md`.

Loopback `/v1/collaboration/message` and `/answer` resolve a run again immediately
before addressing a peer. Callers cannot supply a target session or source.
The parent uses `/v1/delegation/runs/:id/inject`; children use their canonical
parent's `/v1/sessions/:id/inject`; answers use `/answer-question`. No automatic
mutation retry is permitted. Notices use the existing injection sanitizer and
pending-question gate. Routine progress is cached, not repeatedly pasted into
the agent. Unknown question state after reconnect remains explicitly unknown;
Cc's existing parent-first relay/escalation remains the question authority.


Concordia's `/ws?session=<id>` increments `ws_clients` on connect; a
session with an active WS is exempt from the lost-detection scan. Lictor
holds the WS open for the lifetime of the wrapped claude, reconnecting
with exponential backoff (1s → 30s cap) if the connection drops.

Lictor does **not** post explicit heartbeats — the WS already serves that
role. This halves the chatter compared with the old hook-based heartbeat.

### Stat polling (10 minutes)

`gatherRepoStat(cwd)` runs:
- `git rev-parse --abbrev-ref HEAD` → branch
- `git rev-parse --abbrev-ref @{u}` → upstream (if any)
- `git status --porcelain=v1` → staged / unstaged / untracked counts
- `git rev-list --count <upstream>..HEAD` → unpushed
- `git log -1 --format=%H%x09%cI%x09%s` → last commit metadata

Wrapped in `try`/`catch` and a 5s timeout each — if the repo isn't a git
repo, all fields default to null/0/false.

First stat fires immediately on registration so dashboards aren't blank
for 10 minutes. Subsequent stats every 10 min (timer is `unref`'d so it
doesn't keep the process alive past claude's exit).

### Auto title

`buildAutoTitle({ persona, roleLabel, stat, cwd })` produces:

```
[<role>] <repo-leaf> · <branch> ●↑N
```

Pieces are omitted when missing. `roleLabel` is clipped at 24 chars
(prevents a chatty persona name from blowing the title). Manual overrides
via `POST /v1/title` win until cleared with `POST /v1/title/auto`.

### Default `author_label` for chat proxy

Follows the LUDIARS convention of `<role> / <name>` (e.g.
`深掘り型 / 淵渡 一`). Falls back to role-only / name-only / `lictor`
when half the data is missing — never refuses the call purely for label
reasons.

## Trust boundary

There are two functions that hand user-supplied text to the host terminal
/ wrapped TUI; both must sanitize first.

`sanitizeTitle` (src/osc.ts) gates `process.stdout.write` for OSC payloads.
It strips all C0 controls (`\x00-\x1f`) and DEL (`\x7f`) so a malformed
payload can't:
- terminate the OSC string early and inject a new escape,
- send a different OSC,
- inject a BEL outside the sequence.

Also caps length at 200 characters.

`sanitizeRenameArg` (src/sidecar.ts) gates `ctx.ptyWriter` for `/v1/rename`.
It strips C0/DEL (same reasons — could inject other key events), strips a
leading `/` (prevents the caller from sneaking another slash command in
front), trims whitespace, and caps at 200 chars. New endpoints that write
to the pty must use the same pattern; never call `ctx.ptyWriter(rawInput)`.

## Non-goals

- Not a process supervisor: lictor exits with claude, doesn't restart it.
- Not a logger: claude's output passes through unchanged.
- Not a full hook framework (yet): v0.1 proxies a fixed surface; users
  can't register dynamic handlers. v0.4 may add that.

## Skill injection (v0.2)

Lictor is the parent of claude — therefore it can write files into
locations claude scans at startup. We use that to inject **session-scoped**
skills without polluting the user's global `~/.claude/skills/`.

### Layout

```
<workspace>/.lictor/                        .gitignore = "*"
  sessions/<id>/
    .claude/
      skills/
        lictor-persona/SKILL.md          (from Concordia persona.skill_template)
        lictor-session-context/SKILL.md  (memory digest for cwd's repo)
        <user-injected via POST>/SKILL.md
    lictor-hook-settings.json
    ask-marker-system-prompt.txt
    initial-prompt.md
```

Lictor passes `--add-dir <sessionDir>` to `claude`, so claude scans
`<sessionDir>/.claude/skills/` alongside its usual locations. On exit
Lictor removes the whole `<sessionDir>` — no manual cleanup, no leftover
skill clutter.

### Where the session dir lives

The session dir is created under the Ars workspace, never under the user's home.
`src/session-dir.ts` resolves the workspace from `LUDIARS_ROOT`,
`CONCORDIA_WORKSPACE_ROOT`, `EXCUBITOR_ARS_ROOT` or `ARS_ROOT`, else from the
cwd ancestor that holds `.claude/hooks/harness-guard.mjs`. Until 2026-12-01 it
was `~/.claude/lictor/sessions/<id>`, a new untrusted folder on every launch, so
sessions stopped on claude's "Adding a new directory" prompt (default: exit).

`--add-dir` is passed only when the workspace root itself is already trusted in
claude's config; Lictor never writes that trust. When there is no usable
workspace, or it is untrusted, the session still starts, without a fallback
location, and posts `lictor.session_dir.unavailable`. Without a session dir
there are no skills and no Lictor hooks (permission relay, transcript binding),
so a workspace inside the user's home is not supported.

### Why `--add-dir` and not `~/.claude/skills/<id>/` or `--plugin-dir`

- `~/.claude/skills/` is shared across all sessions globally. A session-
  specific skill there leaks into every other concurrent Claude Code
  invocation until cleaned up. `--add-dir` scopes the skill to this one
  session.
- `--plugin-dir` has no folder-trust prompt, but it renames skills to
  `lictor:<name>`, keeps the body and description read at launch, and does not
  see skills added later. Under a trusted workspace `--add-dir` has none of
  these costs.
- Cleanup is atomic — `rmSync` of one dir vs. cherry-picking from a
  shared dir.
- Crash safety — orphaned `<id>` dirs are obvious garbage; a leaked
  skill in `~/.claude/skills/` is invisible noise.

### What gets seeded at startup

1. **`lictor-persona`** — body is `persona.skill_template` straight from
   the Concordia register response. The template already includes the
   "this is just a personality color, never override user requests"
   guardrails Concordia writes for every persona.
2. **`lictor-session-context`** — built by scanning
   `~/.claude/projects/<cwd-encoded>/memory/*.md`. Scoring:
   - +3 if the cwd repo-leaf appears in the filename (e.g.
     `feedback_ks_release_build_required.md` matches when cwd is
     `PrivateGame`)
   - +1 per body occurrence, capped at 3
   Top 3 are pasted, total capped at 8 KiB. `MEMORY.md` (the index) is
   skipped — claude loads it on its own.

### Mid-session updates and the watcher gotcha

Claude Code watches `~/.claude/skills/**/SKILL.md` (and `--add-dir`
equivalents) for file changes. Edits to an *existing* SKILL.md reload
live in subsequent turns. But a **brand-new directory** is only
discovered at scan time (session start).

Lictor's `POST /v1/skill {name, content}` creates the directory if
needed and writes the SKILL.md, so:
- Overwriting `lictor-persona` or `lictor-session-context` → reflected
  in the next turn.
- Creating a never-before-seen `my-new-skill` name → file is written,
  but claude won't notice until restart. The 200 response is honest
  about the write; runtime visibility is a separate question.

We could trigger a fake hot-reload by also `touch`-ing a known existing
SKILL.md after a new dir is created, but that's a hack we don't enable
by default.

### Trust boundary

- Skill name: regex-validated to kebab-case (`^[a-z][a-z0-9-]{0,63}$`),
  so a hook can't traverse out via `../etc/passwd` or write to a
  hostile path.
- Content: 32 KiB cap per skill so a runaway hook can't flood the
  context window.
- The skill dir is under `<workspace>/.lictor/sessions/<sessionId>/` and
  inherits the workspace's permissions.

## Transcript relay + pull

The wrapped agent writes a session JSONL the moment it starts a turn:

- Claude Code: `~/.claude/projects/<cwdEncoded>/<uuid>.jsonl`
- OpenAI Codex CLI: `~/.codex/sessions/<YYYY>/<MM>/<DD>/rollout-<ISO>-<uuid>.jsonl`

`src/transcript-tail.ts` discovers that file (claiming it via a
`<path>.lictor-claim` atomic-create so parallel wrappers in the same cwd
don't double-read), tails it with a 500 ms poll, converts each line to a
slim frame (`lineToFrame`, both provider formats), and **pushes** the
frames to Concordia (`POST /v1/sessions/:id/transcript-frame`) for the Web
UI. The push is fire-and-forget; there is no local history.

`GET /v1/transcript` is the **pull** counterpart: a loopback caller (a
delegation monitor, a sibling session, a smoke check) can ask "what is
this wrapped agent doing right now?" without parsing the TUI or hunting
for the provider's JSONL on disk. It re-reads the already-discovered
JSONL, returns the trailing `limit` lines (1–500, default 50) either as
slim frames or — with `raw=1` — as parsed JSONL objects. The reader
(`readRecentFromFile`) is a pure function over a path so the line-slicing
and frame/raw shaping are unit-tested without spinning up a poll loop.
Returns 503 when transcript-tail never started (no Concordia, or no pty —
e.g. the smoke harness).

### Binding the right JSONL (`transcript_path` authority)

The tail binds to a single JSONL — never mtime-guessing, which is what kills
crosstalk between parallel wrappers — using the SessionStart hook's
**`transcript_path`** as the authoritative source.

**Why not `--session-id` pinning.** Lictor used to pass `--session-id <uuid>` and
claim `<uuid>.jsonl`, but claude-code 2.1.187 **stopped reflecting `--session-id`
in the transcript filename**: it adopts the passed uuid as the logical `session_id`
yet writes the JSONL under a self-generated uuid (`<other>.jsonl`). The SessionStart
hook then reports `transcript_path = <passed-session-id>.jsonl` (verified by dumping
the hook payload) — a path that is never created. Both the computed pin and the
hook authority pointed at that phantom, so the relay never started. The fix is to
**not pass `--session-id`**: claude self-assigns `session_id`, the filename matches
it, and the hook reports the *real* path.

Lictor injects a SessionStart hook (`lictor cli session-id-hook`, added to the
`--settings` file in `harness-hook.ts`) that fires on startup / `/clear` / resume /
compact and writes the hook payload's `transcript_path` to
`<stateDir>/claude-transcript-<lictorId>.txt` (`active-repos.ts` owns the path;
`stateDir` resolves the same way as the active-repos relay). `transcript-tail.ts`'s
`maybeRebind()` reads that file each poll and, when the reported path differs from
the one currently bound, releases the old claim and binds to the real file. Because
the path comes straight from claude it is correct, and it tracks `/clear` rotations
exactly — all without a single mtime comparison, so crosstalk cannot creep back in.

Until the hook first fires, `discover()` **waits** (returns null) rather than
mtime-guessing — the brief startup window is crosstalk-safe by construction. If the
hook authority is configured but no transcript binds within
`LICTOR_TRANSCRIPT_RESOLVE_GRACE_MS` (default 20s), the tail emits a one-shot
**fail-loud** diagnostic to stderr *and* a `lictor.transcript.unresolved` Concordia
event — a stuck relay is never silent. `seq` stays monotonic so Concordia frame
ordering survives any rebind. Non-pin providers (codex/gemini don't fire claude
hooks; their `lictorTranscriptStatePath` is unset) bind via `discoverCodex()`,
which locks onto the `session_meta` `session_id` (or the rollout filename uuid for
local-LLM providers) and never descends to a different session — mtime only ranks
candidates that already passed that lock.

**Reporting the bound path back to Concordia.** Whichever authority decided the
binding, `reportBoundPath()` forwards the path Lictor is *actually* tailing to
`onAuthoritativeTranscriptPath` → `PATCH /v1/sessions/:id { transcript_path }`,
once per distinct path. Previously only `maybeRebind()` reported, so codex sessions
left `transcript_path` null and Concordia had to pair sessions to JSONLs by
**start-time proximity** — which mis-paired two sessions launched seconds apart in
the same cwd. Lictor is the only component that knows the binding, so it states it
and Concordia stops guessing. Every reported path goes through
`safeTranscriptPath()`: realpath'd, `.jsonl`, and inside the provider's transcript
directory, so a hook-supplied (register-API-originated) path can't widen
Concordia's reads beyond the provider tree.

### Submit watchdog (forced Enter)

Lictor's text injection is one-shot: `provider.submitInject` writes `text + \r`
(claude/gemini) or text→delay→`\r` (codex). When the TUI treats the burst as a
bracketed paste the `\r` becomes a literal newline and the text sits unsent in
the input box — the turn never fires. `src/submit-watchdog.ts` is the safety net:
every relay submit path in `wrap.ts` (Concordia `onInject`, ask-marker answer,
pending-question-gate flush) calls `submitWatchdog.arm()` after injecting. A
successful submit makes claude write a `user` message to the JSONL, which
`transcript-tail` surfaces via the generic `onUserMessage` callback →
`noteUserMessage()` disarms the timer. If no user frame arrives within
`LICTOR_SUBMIT_WATCHDOG_MS` (default 2000; `0` disables), the watchdog writes a
lone `\r` to force submission and repeats at the same interval. It is **not**
armed for picker key sequences (those produce a `tool_result`, not a user
frame). This relies on the `transcript_path` rebinding above: if the tail were
stuck on a stale JSONL post-`/clear`, the user frame would never be seen and
every inject would spuriously force Enter.

Retries are bounded (`LICTOR_SUBMIT_WATCHDOG_MAX_RETRIES`, default 5). When the
limit is reached and one more interval passes without a user frame, the
watchdog stops pressing Enter and posts a session event to Concordia
(`POST /v1/sessions/:id/event`, best-effort; Concordia outage only logs):

```json
{ "kind": "lictor.inject.unsubmitted",
  "payload": { "source": "...", "chars": 123, "forced_enter_count": 5,
               "waited_ms": 12000, "provider": "claude" } }
```

The body text is not included. This exists because a TUI can stop accepting
Enter while the text stays in the input box (2026-11-30: after Claude Code's
idle compaction, `[Pasted text #7 +7 lines]` stayed in the box while forced
Enter kept firing every 2 s with no effect, invisible from outside Lictor).

### One socket per session, held until dispatch is ready

Concordia emits the first inject about 1.5 s after the register response, once,
with no acknowledgement and no resend. The reactor cannot be built until the
sidecar, skills and `ctx` exist, which took 8–9 s on a loaded machine. Lictor
used to open a message-less liveness socket at registration and replace it with
a dispatching one later; whatever reached the first socket was discarded, and
nothing recorded the loss.

`src/session-channel.ts` now opens the only socket right after registration,
waits up to 1 s for it to open (later synchronous setup would otherwise delay
the handshake), and `wrap.ts` attaches the reactor to it. Nothing is closed or
reopened. Until attach, `src/session-event-relay.ts` keeps the delivery events
addressed to this session (`session.inject`, `question.answered`,
`taskflow.completion_detected`; at most 50, for at most 120 s) and the latest
`hello`, which `SessionCollaboration` needs to mark itself connected. The rest
of the broadcast is not kept: `/ws` carries every session's events and would
push the deliveries out. Attach replays in arrival order, so injects then enter
the startup inject hold below. An answer to a Concordia-originated question that
arrives before the TUI is ready joins the same hold.

Every discarded delivery is posted (best-effort, no body) as:

```json
{ "kind": "lictor.inject.dropped",
  "payload": { "stage": "pre_attach", "reason": "hold_expired",
               "event_type": "session.inject", "source": "...", "chars": 123,
               "provider": "claude" } }
```

Stages and reasons are listed in `spec/feature/session-event-hold.md`. Events
emitted while no socket is connected (handshake still pending, or between a
disconnect and the reconnect) are not recoverable on the Lictor side.

### Startup inject hold

A Concordia inject that arrives before the wrapped TUI accepts input is lost
(text and Enter go nowhere, no transcript is created), and a startup dialog
such as Claude Code's "New MCP server found in this project" consumes it.
`src/startup-inject-gate.ts` holds `onInject` deliveries until the TUI is
ready, then waits `LICTOR_STARTUP_INJECT_SETTLE_MS` (default 1500) and
releases them in order. Ready means:

- the first pty output has been seen, and
- for claude with the hook settings wired: the SessionStart hook has written
  `<stateDir>/claude-transcript-<lictorId>.txt` during this launch (mtime at or
  after spawn). Other providers, or a launch whose hook settings could not be
  written, use first output + settle only.

If injects are still held after `LICTOR_STARTUP_INJECT_NOTIFY_MS` (default
30000), Lictor posts one `lictor.inject.held_startup` event
(`held_count`, `waited_ms`, `startup_dialog`). Lictor never answers the
dialog itself; approving an MCP server is a human decision. Whether Claude
Code fires SessionStart before or after the MCP approval dialog has not been
measured: if it fires before, the held inject is released into the dialog after
the settle delay, as before this change.

## Initial prompt as a launch argument

Typing the first request into the pty can lose it (see "Startup inject hold":
the hold cannot know whether a startup dialog will swallow the text). A caller
can instead hand Lictor a file through env `LICTOR_INITIAL_PROMPT_FILE`, and
the wrapped CLI receives the request as part of its own command line.

It is an env var, not a `lictor` option: provider args pass through untouched,
and Concordia already merges env into its spawns.

- `src/initial-prompt.ts` validates the file (C0/DEL stripped from the path,
  absolute, regular file, at most 64 KiB, strict UTF-8, non-empty), copies the
  normalized body to `<sessionDir>/initial-prompt.md`, and builds the args. The
  source may live anywhere because the caller cannot know the Lictor session id
  before spawning; only the path on the command line is confined to the session
  dir, which claude already reads through `--add-dir`.
- `wrap.ts` appends the provider's `initialPromptArgs` **last**. For claude:
  `-- "次のファイルを読み、その依頼に従ってください: <staged path>"`. The `--` is
  required because `--add-dir` and `--disallowedTools` are variadic and would
  otherwise take the prompt as a value. The body never goes on the command line
  (`cmd.exe /c` has an 8191-character limit and fragile quoting).
- Only providers that declare `initialPromptArgs` use this (claude today).
- `src/initial-prompt-echo.ts` sits in front of the startup inject gate: after
  an argument delivery, the first inject whose normalized body matches is
  dropped; later ones pass as deliberate resends. A delegation prompt with the
  same body is not pasted either. The caller may therefore keep injecting the
  same text without knowing which route was taken.
- When the argument route is not possible, Lictor launches as before and posts
  (best-effort) a session event, without body or path:

```json
{ "kind": "lictor.initial_prompt.fallback",
  "payload": { "reason": "file-too-large", "provider": "claude" } }
```

The caller's inject then delivers the request through the pty route. Reason
codes are listed in `spec/feature/initial-prompt-launch-arg.md`.

## Bridge attach (Remote Control sessions)

Remote Control starts claude headless (`--print --sdk-url`, stream-json), so
there is no TUI to wrap. `lictor attach` is a pty-less variant: the same
sidecar, Concordia registration (`concordia-session.ts`) and live-state loop
(`live-state.ts`) as `runWrapped`, minus everything that needs a terminal.

- Started by the SessionStart hook `lictor cli attach-hook` (detached, stdout
  discarded, stderr to `<workspace>/.lictor/attached/<sid>.log`).
- Lifetime follows `CLAUDE_PID`; Lictor never kills claude (the cloud session
  owns it). Concordia force-exit only detaches Lictor.
- Port discovery: a record file keyed by the claude session id, because env
  cannot be added to an already-running claude's tool children.
- Lictor ↔ LLM exchange is file-based only: no pty writes, no console tricks.
  Injects are written one file each to
  `<workspace>/.lictor/attached/<sid>/inbox/`; hooks claim them by renaming
  into `delivered/` (so parallel hooks never deliver twice) and return them as
  `additionalContext` (PostToolUse / UserPromptSubmit) or a Stop `block`
  reason. The LLM may also read the folder directly. Undelivered mail survives
  a Lictor crash. A fully idle session receives it on the next turn. No new
  Concordia call or sidecar endpoint is added.

Spec: `spec/feature/bridge-session-attach.md`.

## Structor worktree operations

Sessions connected to Lictor are the sanctioned route, so worktree creation and
cleanup need no separate permission scheme: `POST /v1/worktree` (and
`lictor cli wt`) runs Structor, which checks preconditions itself, refuses with
a reason code (exit 3 → HTTP 409) and writes its own audit log. Lictor only
validates the shape (absolute paths, no leading `-`, no control characters,
git-safe branch names) and runs `structor.exe --json ...` with `execFile`
(no shell). It does not call Concordia, so it works without one. Concordia can
reach it through the session's `metadata.lictor_port`.

Spec: `spec/feature/structor-worktree.md`.

## Delegation prompt auto-inject

When Concordia spawns a lictor-wrapped agent via `POST /v1/delegation/invoke`,
it renders the task prompt to a file and passes its path in the child env as
`CONCORDIA_DELEGATION_PROMPT_FILE` (`Concordia/src/delegation/service.ts` →
`spawner.ts` merges `req.env`). Without Lictor acting on it the spawned agent
(e.g. Codex) starts with an **empty** prompt and a human has to paste the file
by hand — which is exactly what was happening before this was wired.

`src/delegation-inject.ts` closes the loop:

- `loadDelegationPrompt(env, readFile)` — pure: resolves the env path, reads the
  file, and **sanitizes** it for pty injection (strips ANSI CSI sequences and
  C0/DEL control bytes, normalizes CRLF→LF, keeps tab + internal newlines, caps
  at 512 KiB). Returns `null` when the env is unset or the file is missing/empty
  (best-effort — a delegation read failure never blocks the session).
- `createDelegationInjector({prompt, submit, delayMs})` — a one-shot scheduler.
  `wrap.ts` calls `notifyData()` from the pty `onData` handler; the **first**
  output means the TUI is alive, which arms a single `setTimeout(delayMs)` that
  then calls `submit(text)` exactly once. `submit` routes through
  `provider.submitInject(ptyWriter, text)`, so the Codex two-step (text → delay →
  `\r`) vs Claude single-write distinction is reused, not re-implemented.

The readiness heuristic (first-output + delay) is deliberately simple; the delay
is tunable via `LICTOR_DELEGATION_INJECT_DELAY_MS` (default 2500 ms). Both pure
helpers and the once-only scheduler are unit-tested (`tests/delegation-inject.test.ts`)
without a real pty or timer.

## Roadmap

| Version | Adds |
|---------|------|
| v0.0    | Title set/reset, meta GET, health |
| v0.1    | Concordia integration: register / WS / persona / 10-min stat / chat-event-conflicts proxies / auto title |
| v0.2    | Skill injection: per-session `--add-dir`, persona + memory seeds, mid-session POST /v1/skill |
| **v0.3**| **pty wrapper (node-pty) + `/v1/rename` keystroke injection + `lictor cli rename` + `tests/local-server.mjs` dev harness** |
| v0.4    | Windows Terminal pane discovery via `WT_SESSION` + `wt.exe focus-tab`; cross-tab "focus this session" command |
| v0.5    | Generic hook host — users register handler scripts under `~/.claude/lictor/hooks/`, lictor dispatches based on Claude Code hook events relayed by the wrapped claude |
| v0.6    | Pre-spawn `.mcp.json` injection for session-scoped MCP servers |
