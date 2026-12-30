# C++ 移植の進み具合

> 2026-12-30: 移植を終え、TypeScript 版 (`src/`・`tests/`・`bin/lictor.mjs`) は削除した。下の表は対応の記録として残す。

TS の各ファイルを 1 対 1 で C++ に移す。 テストは全部移し終えてからまとめて行う (利用者の指示 2026-12-14)。

## 移植の決まり (担当者向け)

- TS の 1 ファイル = C++ の 1 組。 `src/foo-bar.ts` → `cpp/include/lictor/foo_bar.hpp` + `cpp/src/foo_bar.cpp`
  (サブフォルダはそのまま: `src/attach/x.ts` → `include/lictor/attach/x.hpp`)。 名前空間は `lictor`
  (サブフォルダは `lictor::attach` など)。 関数名は snake_case、 型は PascalCase。 ヘッダ先頭に元 TS のパスを書く。
- 動作は TS と同じにする。 文言 (ログ・エラー・HTTP 応答・JSON のキー順) も同じにする。 改良はしない。
- 実行モデルは `rt.hpp` を読むこと。 `await` は普通の同期呼び出し (待つ間は js lock を外す)、
  await しない promise は `rt::spawn`、 `setTimeout` は `rt::set_timeout`。
- 使う部品: `jsutil.hpp` (`fsx::` / `str::` / `js::`、 `Json` = `portus::Json`)、 `process.hpp`
  (spawnSync = `proc::run`、 spawn = `proc::spawn`)、 `http.hpp` (fetch)、 `node_path.hpp`
  (`node_path::native` = node:path)、 `platform.hpp` (env の UTF-8 読み)、 `osc.hpp`、
  `contracts/contract_runtime.hpp` (Augur の contract-wrap は `contract::observe` で同じ ID・where を残す)。
- JS 正規表現は `std::regex` (ECMAScript)。 `JSON.stringify` は `js::stringify`。
- zod の schema は手書きの検査関数にする (受け付ける形・弾く形を TS と同じに)。
- 信頼境界 (CLAUDE.md): タイトルは `osc::set_title` 経由、 pty へ書く文字列は必ずサニタイズ、
  HTTP は 127.0.0.1 のみ、 Concordia 失敗は握って縮退。
- 置いたファイルは `CMakeLists.txt` の `target_sources` に足す (足すまでビルドされない)。 `_posix.cpp` / `_win.cpp` は OS 別。
- 単体のコンパイル確認 (他の担当の書きかけに影響されない):
  `c++ -std=c++23 -fsyntax-only -Wall -Wextra -Werror -I cpp/include -I /home/user/portus/cpp/include cpp/src/foo.cpp`
- テストは全部移し終えてから。 ここでは書かない。

| TS | 行 | C++ | 状態 |
|---|---|---|---|
| `src/active-repos.ts` | 203 | `cpp/src/active_repos.cpp` | 済 |
| `src/agy-binding.ts` | 90 | `cpp/src/agy_binding.cpp` | 済 |
| `src/agy-database.ts` | 29 | `cpp/src/agy_database.cpp` | 済 |
| `src/agy-pty.ts` | 57 | `cpp/src/agy_pty.cpp` | 済 |
| `src/agy-steps.ts` | 78 | `cpp/src/agy_steps.cpp` | 済 |
| `src/agy-transcript.ts` | 139 | `cpp/src/agy_transcript.cpp` | 済 |
| `src/agy-turns.ts` | 110 | `cpp/src/agy_turns.cpp` | 済 |
| `src/agy-wire.ts` | 79 | `cpp/src/agy_wire.cpp` | 済 |
| `src/answer-code.ts` | 86 | `cpp/src/answer_code.cpp` | 済 |
| `src/ask-json.ts` | 195 | `cpp/src/ask_json.cpp` | 済 |
| `src/ask-marker-activation.ts` | 69 | `cpp/src/ask_marker_activation.cpp` | 済 |
| `src/ask-marker.ts` | 220 | `cpp/src/ask_marker.cpp` | 済 |
| `src/ask-question-hook.ts` | 140 | `cpp/src/ask_question_hook.cpp` | 済 |
| `src/ask-question-relay.ts` | 342 | `cpp/src/ask_question_relay.cpp` | 済 |
| `src/attach/attach-args.ts` | 53 | `cpp/src/attach/attach_args.cpp` | 済 |
| `src/attach/attach-delivery.ts` | 42 | `cpp/src/attach/attach_delivery.cpp` | 済 |
| `src/attach/attach-hook.ts` | 125 | `cpp/src/attach/attach_hook.cpp` | 済 |
| `src/attach/attach-mailbox.ts` | 149 | `cpp/src/attach/attach_mailbox.cpp` | 済 |
| `src/attach/attach-policy.ts` | 99 | `cpp/src/attach/attach_policy.cpp` | 済 |
| `src/attach/attach-port.ts` | 33 | `cpp/src/attach/attach_port.cpp` | 済 |
| `src/attach/attach-reactor.ts` | 39 | `cpp/src/attach/attach_reactor.cpp` | 済 |
| `src/attach/attach-registry.ts` | 114 | `cpp/src/attach/attach_registry.cpp` | 済 |
| `src/attach/attach-runtime.ts` | 103 | `cpp/src/attach/attach_runtime.cpp` | 済 |
| `src/attach/deliver-hook.ts` | 72 | `cpp/src/attach/deliver_hook.cpp` | 済 |
| `src/attach/run-attached.ts` | 174 | `cpp/src/attach/run_attached.cpp` | 済 |
| `src/auto-title.ts` | 57 | `cpp/src/auto_title.cpp` | 済 |
| `src/chat-input.ts` | 46 | `cpp/src/chat_input.cpp` | 済 |
| `src/claude-json.ts` | 107 | `cpp/src/claude_json.cpp` | 済 |
| `src/claude-session-launch.ts` | 75 | `cpp/src/claude_session_launch.cpp` | 済 |
| `src/cli.ts` | 249 | `cpp/src/main.cpp` | 済 |
| `src/client.ts` | 474 | `cpp/src/client.cpp` | 済 |
| `src/codex-app-server-client.ts` | 444 | `cpp/src/codex_app_server_client.cpp` | 済 |
| `src/codex-app-server-session.ts` | 333 | `cpp/src/codex_app_server_session.cpp` | 済 |
| `src/codex-config-file.ts` | 13 | `cpp/src/codex_config_file.cpp` | 済 |
| `src/codex-event-frames.ts` | 249 | `cpp/src/codex_event_frames.cpp` | 済 |
| `src/codex-launch-policy.ts` | 86 | `cpp/src/codex_launch_policy.cpp` | 済 |
| `src/codex-resume-binding.ts` | 19 | `cpp/src/codex_resume_binding.cpp` | 済 |
| `src/codex-session-bootstrap.ts` | 173 | `cpp/src/codex_session_bootstrap.cpp` | 済 |
| `src/codex-transcript-successor.ts` | 64 | `cpp/src/codex_transcript_successor.cpp` | 済 |
| `src/collaboration-transport.ts` | 82 | `cpp/src/collaboration_transport.cpp` | 済 |
| `src/concordia-session.ts` | 148 | `cpp/src/concordia_session.cpp` | 済 |
| `src/concordia-types.ts` | 124 | `cpp/src/concordia_types.cpp` | 済 |
| `src/concordia.ts` | 435 | `cpp/src/concordia.cpp` | 済 |
| `src/conflict-watcher.ts` | 91 | `cpp/src/conflict_watcher.cpp` | 済 |
| `src/contracts/agy-binding.contract.ts` | 9 | `cpp/src/agy_binding.cpp` | 済 |
| `src/contracts/agy-step.contract.ts` | 16 | `cpp/src/agy_steps.cpp` | 済 |
| `src/contracts/agy-turn.contract.ts` | 12 | `cpp/src/agy_turns.cpp` | 済 |
| `src/contracts/chat-input.contract.ts` | 20 | `cpp/src/chat_input.cpp` (C-2) | 済 |
| `src/contracts/contract-runtime.ts` | 187 | `cpp/include/lictor/contracts/contract_runtime.hpp` | 済 |
| `src/contracts/grok-install-paths.contract.ts` | 15 | `cpp/src/provider.cpp` (C-14) | 済 |
| `src/contracts/grok-transcript-frames.contract.ts` | 38 | `cpp/src/grok_transcript_frames.cpp` | 済 |
| `src/contracts/grok-transcript-path.contract.ts` | 10 | `cpp/src/provider.cpp` (C-15) | 済 |
| `src/contracts/grok-transcript-pin.contract.ts` | 36 | `cpp/src/grok_transcript_pin.cpp` | 済 |
| `src/contracts/grok-transcript-session.contract.ts` | 7 | `cpp/src/provider.cpp` (C-18) | 済 |
| `src/contracts/grok-turn-frames.contract.ts` | 31 | `cpp/src/grok_turn_frames.cpp` | 済 |
| `src/contracts/pending-task-payload.contract.ts` | 31 | `cpp/src/pending_tasks.cpp` (C-8) | 済 |
| `src/contracts/pr-submit-guidance.contract.ts` | 8 | `cpp/src/pr_submit.cpp` (C-13) | 済 |
| `src/contracts/pr-submit-outcome.contract.ts` | 26 | `cpp/src/pr_submit.cpp` (C-12) | 済 |
| `src/contracts/report-append.contract.ts` | 16 | `cpp/src/report_append_error.cpp` (C-1) | 済 |
| `src/contracts/session-identity-env.contract.ts` | 21 | `cpp/src/session_identity_env.cpp` (C-5) | 済 |
| `src/contracts/session-auth-headers.contract.ts` | 33 | `cpp/src/session_secret.cpp` (C-23) | 済 |
| `src/contracts/register-headers.contract.ts` | 44 | `cpp/src/session_secret.cpp` (C-22) | 済 |
| `src/contracts/owner-stamp-env.contract.ts` | 25 | `cpp/src/session_secret.cpp` (C-21) | 済 |
| `src/contracts/startup-dialog.contract.ts` | 22 | `cpp/src/startup_inject_gate.cpp` (C-20) | 済 |
| `src/contracts/task-set-args.contract.ts` | 22 | `cpp/src/task_set_args.cpp` (C-3) | 済 |
| `src/contracts/task-set-repo.contract.ts` | 17 | `cpp/src/task_set_repo.cpp` (C-4) | 済 |
| `src/cost-one-shot.ts` | 100 | `cpp/src/cost_one_shot.cpp` | 済 |
| `src/delegation-inject.ts` | 291 | `cpp/src/delegation_inject.cpp` | 済 |
| `src/event-reactor.ts` | 178 | `cpp/src/event_reactor.cpp` | 済 |
| `src/exit-deadline.ts` | 67 | `cpp/src/exit_deadline.cpp` | 済 |
| `src/fs-rpc.ts` | 157 | `cpp/src/fs_rpc.cpp` | 済 |
| `src/graceful-exit.ts` | 98 | `cpp/src/graceful_exit.cpp` | 済 |
| `src/grok-transcript-frames.ts` | 68 | `cpp/src/grok_transcript_frames.cpp` | 済 |
| `src/grok-transcript-pin.ts` | 55 | `cpp/src/grok_transcript_pin.cpp` | 済 |
| `src/grok-turn-frames.ts` | 74 | `cpp/src/grok_turn_frames.cpp` | 済 |
| `src/harness-hook.ts` | 151 | `cpp/src/harness_hook.cpp` | 済 |
| `src/implementation-bind.ts` | 53 | `cpp/src/implementation_bind.cpp` | 済 |
| `src/initial-prompt-echo.ts` | 46 | `cpp/src/initial_prompt_echo.cpp` | 済 |
| `src/initial-prompt.ts` | 139 | `cpp/src/initial_prompt.cpp` | 済 |
| `src/inject-origin.ts` | 48 | `cpp/src/inject_origin.cpp` | 済 |
| `src/inject-report.ts` | 90 | `cpp/src/inject_report.cpp` | 済 |
| `src/lictor-command.ts` | 52 | `cpp/src/lictor_command.cpp` | 済 |
| `src/live-state.ts` | 211 | `cpp/src/live_state.cpp` | 済 |
| `src/local-agent/compaction.ts` | 109 | `cpp/src/local_agent/compaction.cpp` | 済 |
| `src/local-agent/config.ts` | 71 | `cpp/src/local_agent/config.cpp` | 済 |
| `src/local-agent/hooks.ts` | 112 | `cpp/src/local_agent/hooks.cpp` | 済 |
| `src/local-agent/index.ts` | 13 | `cpp/src/local_agent/index.cpp` | 済 |
| `src/local-agent/ollama.ts` | 121 | `cpp/src/local_agent/ollama.cpp` | 済 |
| `src/local-agent/repl.ts` | 182 | `cpp/src/local_agent/repl.cpp` | 済 |
| `src/local-agent/transcript.ts` | 101 | `cpp/src/local_agent/transcript.cpp` | 済 |
| `src/memory-loader.ts` | 100 | `cpp/src/memory_loader.cpp` | 済 |
| `src/meta.ts` | 52 | `cpp/src/meta.cpp` | 済 |
| `src/notification-hook.ts` | 77 | `cpp/src/notification_hook.cpp` | 済 |
| `src/osc.ts` | 42 | `cpp/src/osc.cpp` | 済 |
| `src/pending-question-gate.ts` | 196 | `cpp/src/pending_question_gate.cpp` | 済 |
| `src/pending-stat-instructions.ts` | 34 | `cpp/src/pending_stat_instructions.cpp` | 済 |
| `src/pending-tasks.ts` | 78 | `cpp/src/pending_tasks.cpp` | 済 |
| `src/permission-answer.ts` | 45 | `cpp/src/permission_answer.cpp` | 済 |
| `src/permission-audit-report.ts` | 152 | `cpp/src/permission_audit_report.cpp` | 済 |
| `src/permission-audit.ts` | 102 | `cpp/src/permission_audit.cpp` | 済 |
| `src/permission-evasion.ts` | 39 | `cpp/src/permission_evasion.cpp` | 済 |
| `src/permission-hook.ts` | 107 | `cpp/src/permission_hook.cpp` | 済 |
| `src/permission-log.ts` | 33 | `cpp/src/permission_log.cpp` | 済 |
| `src/permission-notify.ts` | 38 | `cpp/src/permission_notify.cpp` | 済 |
| `src/permission-pending.ts` | 86 | `cpp/src/permission_pending.cpp` | 済 |
| `src/permission-rules.ts` | 180 | `cpp/src/permission_rules.cpp` | 済 |
| `src/permission-runtime.ts` | 273 | `cpp/src/permission_runtime.cpp` | 済 |
| `src/pr-submit-outcome.ts` | 34 | `cpp/src/pr_submit.cpp` | 済 |
| `src/pr-submit-proxy.ts` | 41 | `cpp/src/pr_submit.cpp` | 済 |
| `src/process-tree.ts` | 104 | `cpp/src/process_tree.cpp` | 済 |
| `src/provider-runtime-metadata.ts` | 98 | `cpp/src/provider_runtime_metadata.cpp` | 済 |
| `src/provider.ts` | 760 | `cpp/src/provider.cpp` | 済 |
| `src/repo-origin.ts` | 53 | `cpp/src/repo_origin.cpp` | 済 |
| `src/report-append-error.ts` | 20 | `cpp/src/report_append_error.cpp` | 済 |
| `src/runtime-model-effort.ts` | 76 | `cpp/src/runtime_model_effort.cpp` | 済 |
| `src/send-file-hook.ts` | 81 | `cpp/src/send_file_hook.cpp` | 済 |
| `src/send-file-relay.ts` | 93 | `cpp/src/send_file_relay.cpp` | 済 |
| `src/session-archive.ts` | 137 | `cpp/src/session_archive.cpp` | 済 |
| `src/session-channel.ts` | 42 | `cpp/src/session_channel.cpp` | 済 |
| `src/session-collaboration.ts` | 217 | `cpp/src/session_collaboration.cpp` | 済 |
| `src/session-dir.ts` | 93 | `cpp/src/session_dir.cpp` | 済 |
| `src/session-end-skill.ts` | 106 | `cpp/src/session_end_skill.cpp` | 済 |
| `src/session-event-relay.ts` | 187 | `cpp/src/session_event_relay.cpp` | 済 |
| `src/session-id-hook.ts` | 99 | `cpp/src/session_id_hook.cpp` | 済 |
| `src/session-identity-env.ts` | 39 | `cpp/src/session_identity_env.cpp` | 済 |
| `src/session-secret.ts` | 154 | `cpp/src/session_secret.cpp` | 済 |
| `src/session-shutdown.ts` | 141 | `cpp/src/session_shutdown.cpp` | 済 |
| `src/session-state-authority.ts` | 24 | `cpp/src/session_state_authority.cpp` | 済 |
| `src/session-state-skill.ts` | 42 | `cpp/src/session_state_skill.cpp` | 済 |
| `src/session-store.ts` | 56 | `cpp/src/session_store.cpp` | 済 |
| `src/sidecar.ts` | 1133 | `cpp/src/sidecar.cpp` | 済 |
| `src/skill-injector.ts` | 98 | `cpp/src/skill_injector.cpp` | 済 |
| `src/spawn-context.ts` | 19 | `cpp/src/spawn_context.cpp` | 済 |
| `src/startup-inject-gate.ts` | 265 | `cpp/src/startup_inject_gate.cpp` | 済 |
| `src/stat.ts` | 91 | `cpp/src/stat.cpp` | 済 |
| `src/structor/structor-runner.ts` | 131 | `cpp/src/structor/structor_runner.cpp` | 済 |
| `src/structor/worktree-cli-args.ts` | 28 | `cpp/src/structor/worktree_request.cpp` | 済 |
| `src/structor/worktree-request.ts` | 95 | `cpp/src/structor/worktree_request.cpp` | 済 |
| `src/submit-watchdog.ts` | 140 | `cpp/src/submit_watchdog.cpp` | 済 |
| `src/task-inquiry.ts` | 43 | `cpp/src/task_inquiry.cpp` | 済 |
| `src/task-relay.ts` | 132 | `cpp/src/task_relay.cpp` | 済 |
| `src/task-set-args.ts` | 56 | `cpp/src/task_set_args.cpp` | 済 |
| `src/task-set-repo.ts` | 55 | `cpp/src/task_set_repo.cpp` | 済 |
| `src/transcript-path-report.ts` | 52 | `cpp/src/transcript_path_report.cpp` | 済 |
| `src/transcript-sink.ts` | 275 | `cpp/src/transcript_sink.cpp` | 済 |
| `src/transcript-tail.ts` | 1592 | `cpp/src/transcript_tail.cpp` | 済 |
| `src/user-activity.ts` | 51 | `cpp/src/user_activity.cpp` | 済 |
| `src/version.ts` | 30 | `cpp/include/lictor/version.hpp` | 済 |
| `src/vestigium.ts` | 65 | `cpp/src/vestigium.cpp` | 済 |
| `src/working-target-relay.ts` | 31 | `cpp/src/working_target_relay.cpp` | 済 |
| `src/workspace-trust-seed.ts` | 147 | `cpp/src/workspace_trust_seed.cpp` | 済 |
| `src/wrap.ts` | 1466 | `cpp/src/wrap.cpp` | 済 |
