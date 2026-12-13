# Lictor の C++ 化 — 調査結果と移行計画

- 日付: 2026-12-13
- 状態: Phase 1 着手 (4 hook を移植済み。既定は TS 版のまま)
- 試作: [`cpp/`](../../cpp/README.md) (POSIX のみ。`npm` / `bin/lictor.mjs` には繋いでいない)

## 1. 結論

C++ 化はできる。LUDIARS には既に **Portus C++** (イベントループ / HTTP サーバ / fetch /
WebSocket / JSON / ファイル追従) と **Lorica** (堅牢化) があり、Lictor が Node に頼っている
部分のほぼ全てをこの 2 つで置き換えられる。試作で次を確認した。

| 確認したこと | 結果 |
|---|---|
| 信頼境界のサニタイズ (`sanitizeTitle` / `sanitizeRenameArg` / `sanitizeKeySeq` / `sanitizeSlashCmd`) を TS と同じ結果にできるか | TS から生成した 31 入力 × 4 関数で全一致 (不正 UTF-8、サロゲート対の途中で 200 単位に切れる場合、U+3000 の trim、KELVIN SIGN を含む) |
| Portus 上の sidecar で loopback 限定 + 64 KiB 上限 + 400/503 の応答を再現できるか | 再現できた (上限超過だけ 400 → 413 に変わる。§5) |
| pty でラップし、sidecar 経由の `/rename` 打鍵・OSC タイトル・終了コード伝搬が動くか | Linux (forkpty) で動いた |
| 短命フック (`lictor cli health`) の起動時間 | Node 版 平均 約 60 ms → C++ 版 約 2 ms (この Linux コンテナで 20 回平均) |
| 常駐 wrapper のメモリ | C++ 試作 RSS 約 8.7 MB (Portus の計測では Node 版の常駐は約 62 MB) |

ただし **Windows (主な実行環境) の部分は未検証**。ConPTY 実装は未着手で、Portus の Windows
ビルドも実機では確認されていない (Portus README)。ここが最大のリスクなので、移行は
「Windows で動く最小の縦切り」から始める (§6 Phase 0)。

### 決まったこと (2026-12-13)

- Portus と Lorica は、各サービスが必要に応じて使う (Lictor も必要な部分だけ使う)。
- 移行作業はこのまま続ける。
- 「UI は Os、Gn は使わなかったので不要」 の指示は、 Lictor のどこを指すか確認中
  (Lictor 自身は UI を持たず、 Genius は `/v1/runtime/model-effort` の前段で Cc が使うだけ)。
  確認が取れるまで、 その部分は削らない。

## 2. 現状の規模

| 区分 | 行数 | 主なファイル |
|---|---:|---|
| src 全体 | 19,379 (125 ファイル) | |
| 短命フック・CLI | 約 1,800 | `client.ts` `cli.ts` `*-hook.ts` `attach/*-hook.ts` |
| transcript / provider 解析 | 約 4,800 | `transcript-tail.ts` (1,592) `codex-*` `agy-*` `grok-*` |
| wrapper / sidecar 本体 | 約 4,500 | `wrap.ts` (1,465) `sidecar.ts` (1,133) `provider.ts` (760) |
| Concordia 連携・許可・委託 | 約 3,500 | `concordia*.ts` `permission-*.ts` `delegation-inject.ts` |
| attach (bridge) | 約 1,000 | `attach/*` |
| local-agent (Ollama) | 約 700 | `local-agent/*` |
| zod 契約 | 約 540 | `contracts/*` |
| tests | 12,950 (97 ファイル) | `transcript-tail.test.ts` だけで 2,231 |

正規表現リテラルは約 75 箇所。後読み・`\p{...}` は使っていないので、手書きの照合か
ECMAScript 方言の `std::regex` で置き換えられる (`std::regex` は遅いので、毎行走る
transcript 解析では使わない)。

## 3. 依存の置き換え

| Node 側 | 使っている所 | C++ での置き換え |
|---|---|---|
| `node-pty` (ConPTY / forkpty) | `wrap.ts` `agy-pty.ts` | POSIX: `forkpty` (試作済み)。Windows: `CreatePseudoConsole` + `CreateProcessW` (`PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE`)、`claude.cmd` 解決のための `cmd.exe /d /s /c` は現行どおり |
| `node:http` サーバ | `sidecar.ts` | `portus::HttpServer` (試作済み) |
| `fetch` | Concordia / Ollama / 実装 bind / PR 提出 | `portus::fetch` (同期。ワーカースレッドから呼ぶ) |
| グローバル `WebSocket` | `concordia-session.ts` `session-channel.ts` `attach/run-attached.ts` | `portus::connect_websocket` |
| `zod` | `codex-*` `transcript-sink.ts` `contracts/*` | `portus::Json` + 手書き検証。Augur の C++ 契約ランタイム (`augur/contract_runtime.hpp`、Structor / Vestigium で使用中) に載せる |
| `node:sqlite` | `agy-database.ts` (agy のみ) | SQLite amalgamation を同梱 (読み取り専用の 1 文だけ) |
| `node:zlib` | `session-archive.ts` | zlib。または gzip をやめて無圧縮で書く (要判断) |
| `child_process` | git stat / Structor / codex app-server / hooks | 自前の process 層 (Structor `src/base/process.cpp` が Windows 版の参考になる) |
| `fs.watch` / ポーリング tail | `transcript-tail.ts` | `portus/file_follow.hpp` (識別子・開いた時点の長さ・改行単位の有界読み取り) |
| `@ludiars/vestigium` (writer) | `vestigium.ts` (best-effort) | 当面は JSONL を直接書く小さな writer。Vestigium C++ (`cpp/`) は sink 側なので writer は別途 |
| `process.stdout.write` (OSC) | `osc.ts` | `lictor::Terminal` (試作済み。§5 の排他を参照) |

## 4. LUDIARS の C++ 基盤 (調査した外部リポジトリ)

| リポジトリ | 中身 | Lictor にとって |
|---|---|---|
| LUDIARS/Portus `cpp/` | C++23。poll の単一ループ + ワーカー。HTTP / WS / fetch / JSON / file_follow / log | 土台にする。Linux はテスト全通過、Windows は構文検査のみ |
| LUDIARS/Lorica | 堅牢化 (`lorica_harden_target`)、checked 算術、契約 | Portus 経由で必須。Linux で問題なくビルドできた |
| LUDIARS/Structor | C++23 CLI。**Windows / MSVC 専用** (CMake が他を拒否) | Windows のプロセス・ファイル処理の参考。Lictor は Linux / macOS も要るので、同じ「Windows 専用」方針は取れない |
| LUDIARS/Vestigium `cpp/` | ログ sink (Portus + Lorica) | ビルド構成 (Portus を `add_subdirectory`) の手本 |
| LUDIARS/Augur | 契約の生成・注入 (C++ 版ランタイムあり) | zod 契約の移し先 |
| LUDIARS/Concordia | Lictor が呼ぶ API の正本 | 変更しない。互換面は CLAUDE.md の一覧どおり |
| nyangame/Lictor-migration-attempt-20260805 | 旧 Lictor (TS) の 8/5 時点の写し | リポジトリ移転の痕跡で、言語移行の試みではなかった。参考にする部分は無い |

配布の前例として、Concordia は C++ 製の Canalis を GitHub Release の tag + sha256 で
固定して取り込んでいる (`canalis.release.json`)。Lictor も同じ形 (win32-x64 / linux-x64)
にすれば、CLAUDE.md の「prebuilt のみ、gyp ビルド禁止」の不変条件を保てる。

## 5. 試作で見つかった差異と注意点

1. **サロゲート対の途中で切れる場合**: JS の `slice(0, 200)` は孤立した上位サロゲートを残す。
   端末や pty へ書くと Node は U+FFFD にするので C++ も U+FFFD を出す (一致を確認)。ただし
   `/v1/rename` の応答 `sent` は、TS では `JSON.stringify` が `"\ud83d"` を返し、C++ では
   `"�"` になる。応答を読む側に影響は無いが、完全一致ではない。
2. **本文の上限超過**: TS は 400 `body too large`、Portus は 413。`lictor cli` は 2xx 以外を
   失敗として扱うだけなので実害は無いが、`spec/interface/sidecar-http-api.md` を直す。
3. **Host ヘッダ検査が増える**: 試作では Portus の `allowed_hosts` に `127.0.0.1` と
   `localhost` を入れた (DNS リバインディング対策)。TS 版には無い検査で、`curl` /
   `lictor cli` は通る。強めた方向の変更なので、採用するなら仕様に書く。
4. **書き込みの排他**: Node は 1 スレッドなので 1 回の `write` が割り込まれなかった。C++ では
   pty の出力転送・stdin 転送・sidecar のワーカーが別スレッドになるため、端末と pty master の
   それぞれに mutex を置いた。これを外すと OSC や `/rename ...\r` の途中に別の書き込みが
   挟まり得る。移植の全体で守る規則にする。
5. **Portus の Linux ビルドが main で壊れている**: `cpp/src/log/sink.cpp` で、Augur が注入した
   `#include` が `#ifdef _WIN32` の中にあり、使う側は外にある。試作では手元の写しを直して
   ビルドした。Portus 側の修正が先に要る (Phase 0)。
6. **JSON の孤立サロゲート** (差分テストで確認): `"\ud83d"` のような単独のエスケープを、
   `JSON.parse` はそのまま保ち、 Portus の `Json::parse` は U+FFFD にする。 hook が sidecar へ
   送る観測値の 1 文字が置き換わるだけで、 判断には使っていないので許容する。
   sidecar を移すときは、 注入の手前のサニタイズが U+FFFD を前提にしてよいかを見直す。
8. **TS 版 hook の終了コード**: `ask-question-hook` と `notification-hook` は、 stdin が `null`、
   または `LICTOR_PORT` が有限だが不正 (`70000` / `42.5`) のとき、 未処理の reject が `cli.ts` まで
   届いて exit 1 になる。 コメントの契約 (必ず exit 0) に反しているので、 C++ 版は exit 0 にした。
9. **node-pty の Linux prebuild**: node-pty 1.1 の tarball にある prebuild は darwin / win32 だけで、
   Linux では install スクリプトが `node-gyp rebuild` にフォールバックする。 CLAUDE.md の
   「gyp からのビルド禁止」 は Linux では守れていない (`--ignore-scripts` で入れると `pty.node` が無く、
   `tests/wrap-env.test.ts` と `tests/codex-transport.test.ts` が読み込みで落ちる)。 C++ 化すれば
   forkpty で済むので解消する。

## 6. 移行の段階

TS 版を動かしたまま外側から置き換える。sidecar の HTTP API と Concordia の API を境界として
固定し、それぞれの段階で両方の実装が同じ境界を話す。

| 段階 | 内容 | 規模の目安 | 完了条件 |
|---|---|---|---|
| Phase 0 | Portus の Linux ビルド修正、Windows (MSVC) で Lorica + Portus + 試作を実機ビルド、ConPTY 実装、CI (Linux / Windows) | 試作 + ConPTY 数百行 | Windows Terminal 上で `lictor-cpp wrap claude` が動き、`/rename` と OSC タイトルが効く |
| Phase 1 | 短命フックを C++ に: `permission-hook` `ask-question-hook` `notification-hook` `send-file-hook` `session-id-hook` `attach-hook` `attach-deliver` と `lictor cli` の各サブコマンド。wrapper は TS のまま。`harness-hook.ts` / `lictor-command.ts` が登録するコマンドを exe に向ける | 約 1,800 行 + 依存する純粋関数 | フックの入出力 (stdin JSON → stdout JSON / 終了コード) が TS 版と一致。`permission-hook` はほぼ全ツール呼び出しで起動するので、体感の改善が一番大きい |
| Phase 2 | wrapper と sidecar: pty、タイトル、注入、sidecar 全ルート、Concordia 登録 / WS / stat、許可、委託 inject、skill 注入 | 約 8,000 行 | `tests/smoke-sidecar.mjs` と `smoke-roundtrip.mjs` が C++ 版の sidecar に対して通る |
| Phase 3 | transcript 解析と provider 別処理 (Claude / Codex app-server / agy / grok) | 約 4,800 行 | transcript のテストを JSONL fixture に起こして両実装で一致 |
| Phase 4 | Node 依存の撤去 (`bin/lictor.mjs`、`package.json` の runtime 依存)、Release 配布 | — | `npm install` 無しで動く |

`local-agent` (Ollama) は Lictor の本筋から外れているので、移植せずに切り出すか廃止するかを
先に決める。

### テストの移し方

- 純粋関数は試作と同じく、**TS 実装から fixture を生成して C++ で突き合わせる**
  (`cpp/tests/gen-sanitizer-fixtures.ts`)。読み違いではなく、今出荷している挙動に合わせられる。
- HTTP 境界は既存の smoke スクリプト (`tests/smoke-*.mjs`) を C++ の sidecar に向けて流す。
- TS のテストは各段階で C++ に置き換わるまで消さない。

### Phase 1 の進み具合

| hook | 状態 | 差分テスト |
|---|---|---|
| `permission-hook` (ほぼ全ツール呼び出し) | C++ 版あり | 一致 (U+FFFD の既知差 1 件) |
| `ask-question-hook` (deny 応答を含む) | C++ 版あり | 一致 (TS が exit 1 になる既知差 1 件) |
| `notification-hook` | C++ 版あり | 一致 (TS が exit 1 になる既知差 2 件) |
| `send-file-hook` (64 KiB 上限、 絶対パス判定、 10 件上限) | C++ 版あり | 一致 |
| `session-id-hook` `attach-hook` `attach-deliver` | 未着手 (ファイル書き込み・プロセス起動を含む) | — |

- 切り替え: `LICTOR_NATIVE_HOOKS` に `lictor-cpp` の絶対パスを入れたときだけ、 上の 4 つを
  C++ 版で起動する (`src/harness-hook.ts` の `NATIVE_HOOKS`)。 未設定なら今までどおり。
- 差分テスト: `cpp/tests/hook-parity.mjs` が同じ stdin と `LICTOR_PORT` で両方を起動し、 偽の
  sidecar に届いた要求・stdout・終了コードを比べる (29 件)。
- 起動時間: `permission-hook` 1 回あたり Node 版 平均 57 ms → C++ 版 3 ms (Linux、 20 回平均)。
- Windows で使うには、 Windows 向けの `lictor-cpp` が要る。 hook は pty を使わないので ConPTY
  を待たずにビルドできるが、 Portus は OpenSSL を必須にしているため、 hook の exe にも OpenSSL
  の DLL が付いてくる。 loopback の http しか使わないので、 Portus に OpenSSL 無しの構成を
  足すか、 hook だけ小さな loopback クライアントにするかを Phase 0 で決める。

## 7. 決めてほしいこと

1. **対応 OS**: Windows + Linux で良いか。macOS も続けるか (README は iTerm2 を挙げている)。
   現行は node-pty の prebuild で Windows / macOS / Linux を扱っているので、Structor のような
   Windows 専用にすると今の対応範囲が狭まる。
2. **配布**: Canalis と同じく GitHub Release の tag + sha256 固定で配るか。
3. **進め方**: Phase 0 → Phase 1 (フックだけ先に C++) から始めて良いか。
4. **local-agent** を移植するか、切り出すか。
5. Portus の修正 (§5-5) を Portus 側の PR として出して良いか (このセッションは Portus に
   書き込み権限が無い。追加すれば出せる)。

## 8. 試作の再現手順

```sh
# Lorica を入れる
cmake -S <Lorica> -B build/lorica -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=<prefix> -DBUILD_TESTING=OFF
cmake --build build/lorica && cmake --install build/lorica
# Portus cpp/ (§5-5 の修正が入ったもの) を指して試作をビルド
cmake -S cpp -B build/lictor -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<prefix> -DPORTUS_SOURCE_DIR=<Portus>/cpp
cmake --build build/lictor && ctest --test-dir build/lictor --output-on-failure
# fixture の再生成 (TS 側の挙動が変わったとき)
npx tsx cpp/tests/gen-sanitizer-fixtures.ts
# hook の差分テスト (TS 版は dist を使う)
npm run build && node cpp/tests/hook-parity.mjs build/lictor/lictor-cpp
```
