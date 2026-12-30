# Lictor — CLAUDE notes

LUDIARS short code: **Li**. See `README.md` for usage, `DESIGN.md` for
architecture, `cpp/README.md` for the build.

## When working on this repo

- Stack: **C++ only** (`cpp/`). The TypeScript (Node) version was removed on
  2026-12-30; `cpp/PORTING.md` keeps the old TS → C++ file map. One executable
  (`lictor` / `lictor.exe`) does wrap / cli / attach, with no Node runtime.
- Build with clang (Windows: clang-cl + Ninja in a `vcvars64` shell, `/MT`,
  OpenSSL static). Portus and Lorica are pinned in `.github/workflows/cpp.yml`.
  Follow AIFormat `RULE_CODE_CPP.md` and use Lorica for external input.
- Tests: `ctest --test-dir build --output-on-failure` (`cpp/tests/`). The TS
  fixtures (`cpp/tests/sanitizer-cases.json`, `node-cases.json`) are frozen:
  they pin the behaviour the TS version shipped.
- The version is the single line in `cpp/VERSION`.
- All HTTP endpoints must keep the `127.0.0.1` guard. This is a security
  invariant, not a code style preference.
- Title sanitization (`cpp/src/osc.cpp`, `osc::set_title`) is the trust
  boundary. New writers must funnel through it, never write raw payloads to
  the terminal.
- Keystroke injection (the pty writer) is the OTHER trust boundary. Any
  endpoint that writes to the pty MUST sanitize first (the `sanitize_*`
  functions in `cpp/src/text.cpp`: strip C0/DEL, strip a leading `/` to prevent
  slash-command chaining, cap length, trim). Never write raw user input.
- Concordia integration is best-effort. Anything that calls Concordia
  must catch and degrade — Lictor users should never see a crash from a
  coordinator outage.

## When adding a sidecar endpoint

1. Document in `README.md` table.
2. Add to `DESIGN.md` if it changes the protocol surface (new verb / new
   Concordia call).
3. Loopback guard runs first in every handler (all routes funnel through
   `cpp/src/sidecar.cpp`).
4. Body cap stays at 64 KiB unless there's a real reason to raise it.
5. If the endpoint proxies to Concordia, return 503 (not 500) when there is
   no Concordia client. Tests must cover the null path (`cpp/tests/test_main.cpp`).

## Skill injection module (v0.2)

- The per-session dir lives in `<workspace>/.lictor/sessions/`
  (`cpp/src/session_dir.cpp`). Never create it under the user's home, and pass it
  with `--add-dir` only when the workspace root is already trusted; never write
  that trust.
- `cpp/src/skill_injector.cpp` owns the per-session dir lifecycle. Always go
  through its write / delete functions — they enforce the name regex and the
  32 KiB body cap.
- `cpp/src/memory_loader.cpp` is pure: given `(memoryDir, repoLeaf)` it
  returns matched files with scores.
- The project-key encoding mirrors how Claude Code names
  `~/.claude/projects/<key>/`. If Anthropic ever changes that encoding,
  patch only the one function.

## Cross-repo touchpoints

- `LUDIARS/LUDIARS` (`PROJECT-CODES.md`) — Li registered (PR #21 merged).
- `LUDIARS/Concordia` — Lictor depends on `/v1/sessions`, `/v1/stat/:id`,
  `/v1/chat`, `/v1/sessions/:id/event`, `/v1/sessions/:id/discord-channels`,
  `/v1/reports/:id/append`, `/v1/monitor/conflicts`, and `/ws?session=`.
  Breaking changes there should bump Lictor's compat surface. Concordia
  launches Lictor through `runtime.lictor_mode` (`prod` = the exe in
  `runtime.lictor_prod_exe`) and recognises `lictor(.exe)` / `lictor-cpp(.exe)`
  processes in its reaper.
- Discord relay is Lictor-mediated (anti-crosstalk): Lictor holds its
  session/meta Discord channel ids (fetched via `discord-channels`) and
  stamps `session_id` + `discord_channel_id` on every chat relay so the AI
  never names a session. See `Concordia/spec/discord-lictor-relay.md`.

## デプロイの注意

- main へマージしても、配っている実行ファイルは変わらない。`cpp/README.md` の手順で
  組み立て直し、各 PC の `lictor.exe` (本社PCは `%LOCALAPPDATA%\Programs\Lictor\lictor.exe`)
  を置き換える。
- 既に起動中の wrapper は古い実行ファイルのまま動く。反映には該当セッションの
  Lictor 再起動 (再 spawn) が必要。
