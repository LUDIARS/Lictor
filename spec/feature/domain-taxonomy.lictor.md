# Domain taxonomy: lictor

This curated taxonomy registers the Lictor paths changed by the task-declaration
reliability fix for Anatomia domain detection. It defines responsibility boundaries;
it does not move code or add architecture gates.

## session-coordination

Per-session CLI and sidecar control paths that declare work to Concordia, apply
confirmed provider settings, and keep optional observability outside the control
dependency chain.

- **task-declaration-cli**: short-lived `lictor cli task get/set` dispatch and the
  sidecar task relay (`src/cli.ts`, `src/task-relay.ts`).
- **optional-observability-boundary**: best-effort Vestigium loading for long-running
  providers and `cli local-agent` only (`src/vestigium.ts`).
- **runtime-model-effort-control**: validate and apply an already-confirmed model/effort
  pair to the wrapped provider, serialize PTY writes, and report explicit runtime
  metadata (`src/runtime-model-effort.ts`, `src/provider-runtime-metadata.ts`,
  `src/sidecar.ts`). Genius judgment and confirmation UI remain Cc responsibilities.
- **root-build-freshness**: prevent the source checkout from starting an older ignored
  `dist/` bundle (`bin/lictor.mjs`, `scripts/ensure-root-build.mjs`).

The command contract and dependency boundary are specified in
[`task-protocol.md`](./task-protocol.md). Vestigium degradation behavior is specified
in [`../setup/setup.md`](../setup/setup.md). Runtime provider application is specified
in [`runtime-model-effort.md`](./runtime-model-effort.md); root build freshness is
specified by `SETUP-ROOT-BUILD-FRESHNESS`.

## permission-governance

Claude Code's permission routing. This domain owns the boundary between
Claude-native permission decisions and the coordinator-backed confirmation UI.

- **claude-native-decision-boundary**: PreToolUse emits no hook decision in any
  permission mode, so Claude Code always applies its own policy
  (`src/permission-hook.ts`). The hook only records the attempted call
  (`src/permission-pending.ts`).
- **stopped-for-a-human trigger**: the coordinator-backed card is raised from the
  `Notification` hook, the one signal that Claude actually stopped for a human
  (`src/notification-hook.ts`, `src/permission-notify.ts`,
  `src/permission-runtime.ts`). Deciding at PreToolUse instead put a card in front
  of calls settings.json already allowed.
- **audit trail**: every recorded call is written with the settings rule it matched
  and any prefix-rule evasion markers (`src/permission-audit.ts`,
  `src/permission-rules.ts`, `src/permission-evasion.ts`).

The behavioral contract is [`permission-proxy.md`](./permission-proxy.md)
(`SPEC-PERMISSION-PROXY`).

## ask-marker-relay

The text-protocol question path: deciding whether ask markers are detectable,
steering the model to emit them, parsing them out of the transcript, and getting
them to Concordia without ever dropping a question silently.

- **activation-planning**: pure provider/Concordia/injector → enabled + injection
  decision (`src/ask-marker-activation.ts`). Detection capability is deliberately
  independent of session-scoped skill injection, because Codex declares
  `supportsSkills: false` and therefore has no `SkillInjector`.
- **marker-parsing**: steering bodies, prompt file writing, lenient JSON extraction
  and the raw-ask fallback rendering (`src/ask-marker.ts`, `src/ask-json.ts`).
- **pending-question-egress**: pending-question POST / resolve and option
  normalization (`src/ask-question-relay.ts`).

The relay contract (split send order, single card post, raw fallback on registration
failure, and which side strips raw markers) is specified in
[`transcript-relay.md`](./transcript-relay.md) (`SPEC-ASK-MARKER-ACTIVATION`,
`SPEC-ASK-MARKER-RELAY-CONTRACT`). Gate behavior for
registered questions is specified in
[`askquestion-pending-gate.md`](./askquestion-pending-gate.md).

### Analyzer policy boundary

Lictor does not adopt Anatomia's built-in `transition-guard-example` policy. Names such as
`NotifyState` and `TaskState` are ordinary immutable state values; calls that construct them
from `runWrapped` are not forbidden direct state mutation. The tracked local override keeps
that example policy rule-free so it cannot block unrelated wrapper changes.

## session-artifact-relay

Relay of session artifacts to the Discord session channel. This domain owns the gap
between "the harness received the file" and "the remote viewer can see it".

- **post-tool-capture**: `PostToolUse` (matcher `SendUserFile`) forwards only the tool's
  `files` / `caption` to the sidecar and never decides what is worth sending
  (`src/send-file-hook.ts`, `src/send-file-relay.ts`).
- **attachment-egress**: the sidecar posts the paths as Concordia chat `attachment_paths`
  on channel `system`, stamping `session_id` and the destination channel itself
  (`src/sidecar.ts`).
- **refusal-fallback**: when Concordia refuses the attachment (path outside the allowed
  roots), a public reason and file names are posted as text instead of being dropped;
  absolute paths and upstream response bodies are not disclosed.

The relay contract is specified in [`send-user-file-relay.md`](./send-user-file-relay.md)
(`SPEC-SENDFILE-RELAY-001` .. `003`).

## C++ 版 (`cpp/`) の割り当て

C++ のファイルは、 移植元の TS ファイルと同じドメインに入れる (`src/foo-bar.ts` → `cpp/include/lictor/foo_bar.hpp` と
`cpp/src/foo_bar.cpp`)。 正本は `spec/domains/*.domain.json` の `membership` で、 各ファイルの 1 行目の
`// Domain: <name>` はその写し (AIFormat §C8.7)。 1 ファイルは 1 つのドメインだけに属する。

- **bridge-attach**: Remote Control セッションへの後付け (`src/attach/`、 `cpp/src/attach/`)。
- **structor-worktree**: worktree 操作を Structor に任せる経路 (`src/structor/`、 `cpp/src/structor/`)。
- **native-runtime**: TS に対応するファイルがない、 C++ 版だけの土台 (js lock、 path、 JSON、 子プロセス、 HTTP、 pty など)。

複数の TS ファイルをまとめた C++ のファイルは、 主な責務の側に入れている。

- `cpp/src/hooks.cpp` は permission-governance。 質問の hook (ask-marker-relay) と、 ファイル送信の hook (session-artifact-relay) も含む。
- `cpp/src/file_hooks.cpp` は bridge-attach。 SessionStart の hook (session-coordination) も含む。
