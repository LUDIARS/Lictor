# Lictor C++ 試作

C++ 化の調査用の試作。計画と結果は [spec/plan/2026-12-13-cpp-migration.md](../spec/plan/2026-12-13-cpp-migration.md)。
`npm` / `bin/lictor.mjs` には繋いでいないので、今の Lictor の動作には影響しない。

| ファイル | 中身 | TS の元 |
|---|---|---|
| `src/text.cpp` | 信頼境界のサニタイズ (UTF-16 単位の切り詰め、JS の trim、Node と同じ不正 UTF-8 の置換) | `src/osc.ts` `src/sidecar.ts` |
| `src/terminal.cpp` | 端末への書き込みと OSC タイトル (スレッド間で排他) | `src/osc.ts` |
| `src/pty_posix.cpp` | forkpty で子を起動・リサイズ・終了待ち (Windows の ConPTY は未実装) | `node-pty` |
| `src/sidecar.cpp` | Portus 上の loopback sidecar: `/v1/health` `/v1/version` `/v1/title` `/v1/title/auto` `/v1/rename` `/v1/keys` | `src/sidecar.ts` |
| `src/main.cpp` | `lictor-cpp wrap <cmd>` と `lictor-cpp cli <health\|version\|title\|rename>` | `src/wrap.ts` `src/client.ts` |
| `tests/test_main.cpp` | TS から生成した fixture との突き合わせと sidecar の応答 | — |
| `tests/gen-sanitizer-fixtures.ts` | `tests/sanitizer-cases.json` を TS 実装から生成 | — |

ビルド手順は計画書 §8。Portus と Lorica が必要。
