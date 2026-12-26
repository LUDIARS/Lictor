# Lictor C++ 版

`src/` の TypeScript 実装を C++ に移したもの。 計画は
[spec/plan/2026-12-13-cpp-migration.md](../spec/plan/2026-12-13-cpp-migration.md)、
ファイルごとの対応表は [PORTING.md](PORTING.md)。

実行ファイル 1 つ (`lictor` / `lictor.exe`) で TS 版と同じコマンドが動く。
Node も `npm install` も要らない。

```sh
lictor claude [args...]     # wrap (claude / codex / gemini / agy / grok / gemma4-12)
lictor cli <sub> ...        # sidecar クライアントと hook
lictor attach ...           # Remote Control セッションへの attach
```

C++ 版で起動したセッションは、 注入する hook の command も C++ の実行ファイル自身を指す
(`lictor_command.cpp`)。 そのためセッション全体が Node 無しで閉じる。

## 置き換えたもの

| Node のもの | C++ |
|---|---|
| `node-pty` | `src/pty_posix.cpp` (forkpty) / `src/pty_win.cpp` (ConPTY) |
| `process.stdin` / `stdout` (raw mode・resize) | `src/pty.cpp` + 上の 2 つ (`lictor::console`) |
| `process.on("SIGINT")` など | `src/signals_posix.cpp` / `src/signals_win.cpp` |
| イベントループ・タイマー・await | `src/rt.cpp` (Portus の EventLoop と「js lock」) |
| `fetch` / `http.createServer` / `WebSocket` | Portus |
| `node:sqlite` 相当 (agy の会話 DB) | SQLite 3.50.4 (`cmake/deps/sqlite.cmake`) |
| `zlib.gzipSync` (セッションログの保存) | miniz 3.1.0 (`cmake/deps/miniz.cmake`) |

TS 版に無い物: セッションの登録先への取り次ぎ (`src/link/`)。Lictor の側は小さな口だけで、鍵を持って接続するのは別の実行ファイル `lictor-link`
(`src/registry/`、Celeritas、`cmake/deps/celeritas.cmake`)。`lictor-link` は既定ではビルドしない。

## ビルド

Portus と Lorica が要る (CI は `.github/workflows/cpp.yml` のとおり commit 固定)。

```sh
cmake -S cpp -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPORTUS_SOURCE_DIR=<Portus>/cpp -DCMAKE_PREFIX_PATH=<Lorica の install 先>
cmake --build build
ctest --test-dir build --output-on-failure
node cpp/tests/hook-parity.mjs build/lictor-cpp   # TS 版との差分テスト (要 npm run build)
```

`-DLICTOR_BUILD_REGISTRY_LINK=ON` を足すと、登録先への常駐 `lictor-link` とその試験も組み立てる。契約の実行時つきの Lorica が要り、
`lictor-link` の隣に Lorica の契約のライブラリ (Windows では `lorica_contracts.dll`) を置く。Lictor の実行ファイルは、これまでどおり 1 つで動く。
`lictor-link` は、まだ配っていない。動かし方は [`../spec/interface/registry-link.md`](../spec/interface/registry-link.md)。

Windows は OpenSSL と C++ ランタイムを静的リンクする (vcpkg `x64-windows-static`、 /MT)。
`v*` タグを打つと CI が Linux / Windows の実行ファイルを GitHub Release に載せる。

## テスト

| ファイル | 中身 |
|---|---|
| `tests/test_main.cpp` | TS から生成した fixture との突き合わせと sidecar の応答 |
| `tests/test_session_registry.cpp` | 登録先を分けたときの行き先と、配送の受け取り |
| `tests/test_link_pipe.cpp` | Lictor と常駐の間の口。つなげる利用者、混雑、途中で落ちたとき、ファイルの許可 |
| `tests/test_registry_link.cpp` | Lictor の口から登録先までの通し (本物の接続。鍵はその場で作る) |
| `tests/link-accounts.sh` / `.ps1` | 本物の `lictor-link` と、別の利用者のプログラム。管理者で動かす (ctest には入らない) |
| `tests/hook-parity.mjs` | hook を TS 版と C++ 版で同じ入力から起動して比べる差分テスト |
| `tests/gen-node-fixtures.mjs` | `tests/node-cases.json` を Node から生成 |
| `tests/gen-sanitizer-fixtures.ts` | `tests/sanitizer-cases.json` を TS 実装から生成 |

TS のテスト (`npm test`) は C++ 側に置き換わるまで残す。 TS 版は差分テストの基準として残っている。
