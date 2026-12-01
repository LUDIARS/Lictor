# テスト設計

ランナーは **`node:test` + `tsx`**（`npm test` = `node --test --import tsx tests/*.test.ts`）。
CI（`.github/workflows/ci.yml`）で build / typecheck / unit / smoke-sidecar を実行。
方針は AIFormat [`RULE_TEST.md`](https://github.com/LUDIARS/AIFormat/blob/main/RULE_TEST.md)。

> Lictor は **ローカルアプリ（CLI ラッパ）** 種別。重視点は 2 つの trust boundary
> （タイトルサニタイズ・キーストローク注入）と、Concordia 不在時の graceful 劣化。

## 種別と対象

### 1. ビルド / 型チェック（CI 必須）
- `npm run build`（tsc）/ `npm run typecheck`（--noEmit）。

### 2. ユニット（`node:test`、ネットワーク不要）
`tests/*.test.ts`（18+ 本）。重点:
- **サニタイズ（trust boundary）**: `osc.test.ts`（C0 除去・長さ cap・多バイト保持）、
  `rename.test.ts` / `slash-keys.test.ts`（先頭 `/` 除去・slash チェイン防止）。
- **provider 判定**: `provider.test.ts`（claude vs codex）。
- **セッション用フォルダ**: `session-dir-location.test.ts`（ワークスペース配下に作り homedir
  配下に作らない・未 trust のフォルダを `--add-dir` に渡さないことの回帰テストと、
  `src/` / `tests/` の走査）。テストは `SkillInjector` に一時フォルダの `sessionsRoot` を渡す。
- **skill 注入**: `skill-injector.test.ts`（name 正規表現・32 KiB cap・write/delete）、
  `memory-loader.test.ts`（repo 関連メモリのスコアリング）。
- **Concordia 連携**: `concordia.test.ts`（登録）、`event-reactor.test.ts`、
  `task-relay.test.ts`、`discord-channels.test.ts`、`ask-question-relay.test.ts`、
  `permission-proxy.test.ts`、`delegation-inject.test.ts`、`transcript-tail.test.ts`。
- **登録直後の配送**: `session-channel.test.ts`（擬似 WebSocket サーバへ接続し、reactor の
  準備前に届いた inject / 回答が順に届くこと、接続を張り替えないこと）、
  `session-event-relay.test.ts`（保持の対象・上限・期限・終了時の通知）、
  `startup-inject-gate.test.ts`、`inject-report.test.ts`（本文を載せない通知）。
  Cc と Lictor の連携を直すときは、再現する回帰テストを同じ変更に入れる。
- **最初の依頼文の起動引数渡し**: `initial-prompt.test.ts`（path / 内容の検査、引数組み立て、
  非対応 provider の縮退）、`initial-prompt-echo.test.ts`（同じ本文を打鍵経路へ重ねない）。
- **chat CLI 入力**: `chat-input.test.ts`（位置引数互換、UTF-8 ファイルの日本語・改行・
  引用符・BOM 保持規則、入力エラーの秘匿・未送信、失敗時の再送なし）。
  HTTP はモックで捕捉し、sidecar や実配送を起動しない。
- **許可カードの発火点**: `permission-runtime.test.ts`（記録 → Notification → 投稿 →
  打鍵回答の全経路・待機催促の除外・二重回答防止・回答期限）、
  `permission-hook.test.ts`（観測専用 hook の stdout/exit 契約）、
  `permission-notification.test.ts`（message 分類・観測バッファ・打鍵列）、
  `permission-rules.test.ts`（監査注記の規則マッチ・迂回検出・集計）。
  時間依存は実時間を待たず論理時計を注入する。 hook がツールをブロックしている以上、
  sidecar 側で待って判断する設計は成立しない（記録だけして Notification を待つ）。
- **vendored ビルド**: `build-vendored-deps.test.ts`（`dist` vs `src` の鮮度判定・
  import 時に副作用が無いこと）。実際の `npm install` / `npm run build` の起動は
  対象外なので、`npm run setup` と `bin/lictor.mjs` の自己修復経路自体は
  素の clone での実インストールでしか確認できない。
- **その他**: `active-repos.test.ts`、`auto-title.test.ts`、`version.test.ts`、
  `vestigium-optional.test.ts`（観測 package 欠落時の縮退）。

### 3. smoke（CI 必須・Concordia 不在）
- `tests/smoke-sidecar.mjs` — in-process sidecar。全 HTTP エンドポイントを叩き、
  **Concordia 不在時に 503 を返す経路**（chat/report/event/transcript 等）を確認。

### 4. round-trip（CI 対象外・手動）
- `tests/smoke-roundtrip.mjs` — `127.0.0.1:11111` の実 Concordia に対し
  `lictor-smoke-<uuid>` セッションを作成→削除する通し。
- `tests/local-server.mjs` — 長時間稼働 sidecar（ptyWriter→stdout logger）。
  別端末から sidecar を curl して HTTP 層を反復確認する用途。

## 充実度の見方（やること）
- 「何を充実とみなすか」= **2 trust boundary のサニタイズ網羅** と
  **Concordia 503 フォールバック**。ここが薄いと不充実。
- [ ] ConPTY ストレス下の pty 注入 / skill 注入の race は未カバー（将来）。
