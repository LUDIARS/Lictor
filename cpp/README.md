# Lictor C++ 試作

C++ 化の調査用の試作。計画と結果は [spec/plan/2026-12-13-cpp-migration.md](../spec/plan/2026-12-13-cpp-migration.md)。
`LICTOR_NATIVE_HOOKS` に実行ファイルを指定したときだけ、 Lictor が注入する 5 つの hook がこちらで動く (`attach-deliver` は利用者の設定で直接指す)。 未設定なら今の Lictor の動作は変わらない。

| ファイル | 中身 | TS の元 |
|---|---|---|
| `src/text.cpp` | 信頼境界のサニタイズ (UTF-16 単位の切り詰め、JS の trim、Node と同じ不正 UTF-8 の置換) | `src/osc.ts` `src/sidecar.ts` |
| `src/terminal.cpp` | 端末への書き込みと OSC タイトル (スレッド間で排他) | `src/osc.ts` |
| `src/pty_posix.cpp` | forkpty で子を起動・リサイズ・終了待ち (Windows の ConPTY は未実装) | `node-pty` |
| `src/platform.cpp` | env / 引数 / cwd / ホーム / ファイル名 / stdin・stdout を UTF-8 で扱う OS 層 (Windows はワイド文字 API) | Node の `process` `os` |
| `src/sidecar.cpp` | Portus 上の loopback sidecar: `/v1/health` `/v1/version` `/v1/title` `/v1/title/auto` `/v1/rename` `/v1/keys` | `src/sidecar.ts` |
| `src/hooks.cpp` | `permission-hook` `ask-question-hook` `notification-hook` `send-file-hook` | `src/*-hook.ts` `src/send-file-relay.ts` |
| `src/file_hooks.cpp` | `session-id-hook` と `attach-deliver` (state ファイル・郵便受け) | `src/session-id-hook.ts` `src/attach/deliver-hook.ts` ほか |
| `src/js_json.cpp` | `JSON.stringify` と同じバイト列の出力 | — |
| `src/node_path.cpp` | `node:path` の posix 版と win32 版、 実行中の OS に合わせる `native` | Node `lib/path.js` |
| `src/js_lower_table.inc` | `String.prototype.toLowerCase` の表 (`tests/gen-lower-table.mjs` が Node から生成) | — |
| `src/main.cpp` | `lictor-cpp wrap <cmd>` と `lictor-cpp cli <health\|version\|title\|rename>` | `src/wrap.ts` `src/client.ts` |
| `tests/test_main.cpp` | TS から生成した fixture との突き合わせと sidecar の応答 | — |
| `tests/hook-parity.mjs` | hook を TS 版と C++ 版で同じ入力から起動して比べる差分テスト | — |
| `tests/gen-node-fixtures.mjs` | `tests/node-cases.json` (`node:path` の posix / win32、 `toLowerCase`、 数値、 `JSON.stringify` の期待値) を Node から生成 | — |
| `tests/gen-sanitizer-fixtures.ts` | `tests/sanitizer-cases.json` を TS 実装から生成 | — |

ビルド手順は計画書 §8。Portus と Lorica が必要。 CI は `.github/workflows/cpp.yml` (Linux と Windows / MSVC。
Windows は OpenSSL と C++ ランタイムを静的リンク)。 Windows では hook と `cli` が動き、 `wrap` は ConPTY の実装待ち。
