# Domain taxonomy: lictor

This curated taxonomy describes the Anatomia domains of Lictor. It defines responsibility
boundaries; the authoritative file lists are the `membership` entries in
[`spec/domains/`](../domains/).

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

## registry-link

The one resident program per PC (`lictor-link`) that holds Lictor's service key and
credential under an account of its own, and the small client side in Lictor that hands
it requests about sessions (`cpp/src/link/`). Carrying the registry's contract itself
stays in session-coordination (`cpp/src/registry/`). The behavioral contract is
[`registry-link.md`](../interface/registry-link.md) (`SPEC-REGISTRY-LINK`).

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

## codex-runtime-bridge

Codex app-server との橋渡しと、 provider ごとの差。 起動の方針、 イベントの読み取り、 再開の結び付け
(`src/codex-*.ts`) と、 どの CLI をどう起動しどの記録を読むか (`src/provider.ts`)。
仕様は [`codex-first-turn-transcript-sequence.md`](./codex-first-turn-transcript-sequence.md) と
[`explicit-codex-resume.md`](./explicit-codex-resume.md)。

## context-injection

セッションへ文脈を差し込む経路。 skill と memory の注入、 委託 prompt と最初の依頼文、 保留タスクの提示、
起動画面が閉じるまでの保留 (`src/startup-inject-gate.ts`)、 差し込めなかったときの通知 (`src/inject-report.ts`)。
仕様は [`skill-injection.md`](./skill-injection.md)、 [`delegation-inject.md`](./delegation-inject.md)、
[`initial-prompt-launch-arg.md`](./initial-prompt-launch-arg.md)、 [`session-event-hold.md`](./session-event-hold.md)。

## transcript-observation

セッションの記録の読み取りと観測。 transcript の追尾と送信 (`src/transcript-*.ts`、 `src/agy-*.ts`、 `src/grok-*.ts`)、
稼働状況とコストの集計、 端末タイトル (`src/osc.ts`、 `src/auto-title.ts`)。
仕様は [`transcript-relay.md`](./transcript-relay.md)、 [`transcript-path-report.md`](./transcript-path-report.md)、
[`terminal-title.md`](./terminal-title.md)。

## local-agent

ローカル LLM で動く軽量エージェント (`src/local-agent/`)。 仕様は [`local-llm-agent.md`](./local-llm-agent.md)。

## test-support

複数のドメインにまたがる検証と、 開発用の補助。 sidecar の通し確認、 C++ 版の突き合わせテスト (`cpp/tests/`)、
依存部品を用意する script (`scripts/`)。 製品の機能は持たない。

## 1 ファイル 1 ドメイン

TS・C++・テスト・Augur の契約 (`src/contracts/`) のどれも、 1 ファイルは 1 つのドメインだけに属する。

- テストは、 確かめる対象と同じドメインに置く。 1 つに決まらない通し確認だけを test-support に置く。
- 契約の述語は、 契約を付ける関数のファイルと同じドメインに置く。
- 複数のドメインを組み合わせるファイルは、 組み立てる側のドメインに置く (`src/wrap.ts` と `src/sidecar.ts` は
  session-coordination、 `src/transcript-tail.ts` は transcript-observation)。

## 層

層の宣言は [`.anatomia/layers.json`](../../.anatomia/layers.json)。 依存は内向きだけを許す。

| 層 (内から外) | 中身 |
|---|---|
| infrastructure | C++ 版の土台 (`native-runtime`) と契約ランタイム |
| domain-logic | 各ドメインの処理 |
| application | 起動口と組み立て (`cli` / `main`、 `client`、 `sidecar`、 `wrap`、 `run_attached`) |
| shared | テストと開発用の script (どの層にも触れてよい) |

`anatomia domain-review --by-layer` が挙げる違反には、 同じ名前の関数 (`get`、 `ok`、 `resolve` など) を取り違えた
呼び出しが多く混じる。 C++ の実際の依存は `#include` で確かめる。

## C++ 版 (`cpp/`) の割り当て

C++ のファイルは、 移植元の TS ファイルと同じドメインに入れる (`src/foo-bar.ts` → `cpp/include/lictor/foo_bar.hpp` と
`cpp/src/foo_bar.cpp`)。 正本は `spec/domains/*.domain.json` の `membership` で、 各ファイルの 1 行目の
`// Domain: <name>` はその写し (AIFormat §C8.7)。 1 ファイルは 1 つのドメインだけに属する。

- **bridge-attach**: Remote Control セッションへの後付け (`src/attach/`、 `cpp/src/attach/`)。
- **structor-worktree**: worktree 操作を Structor に任せる経路 (`src/structor/`、 `cpp/src/structor/`)。
- **native-runtime**: TS に対応するファイルがない、 C++ 版だけの土台 (js lock、 path、 JSON、 子プロセス、 HTTP、 pty など)。

- OS ごとの処理は `<name>_win.cpp` / `<name>_posix.cpp` に分け、 できるだけ native-runtime に置く。
- 短命の hook は TS と同じく 1 つずつのファイルにする。 共通の「標準入力を読み、 sidecar へ 1 回送る」処理だけを
  `cpp/src/hook_post.cpp` (session-coordination) に置く。
