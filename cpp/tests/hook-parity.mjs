// Differential test: run each hook from the TypeScript build (dist/cli.js) and
// from the C++ prototype with the same stdin and LICTOR_PORT, against one fake
// sidecar, and compare what reached the sidecar, stdout and the exit code.
//   npm run build && node cpp/tests/hook-parity.mjs <path to lictor-cpp>
import { mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { isDeepStrictEqual } from "node:util";
import { fileURLToPath } from "node:url";

// Absolute, so spawn does not look a bare relative path up on PATH.
const cppBin = process.argv[2] && resolve(process.argv[2]);
if (!cppBin) {
  console.error("usage: node cpp/tests/hook-parity.mjs <lictor-cpp>");
  process.exit(2);
}
const tsCli = fileURLToPath(new URL("../../dist/cli.js", import.meta.url));

let received = [];
let disabled = false;
const server = createServer((req, res) => {
  const chunks = [];
  req.on("data", (c) => chunks.push(c));
  req.on("end", () => {
    const raw = Buffer.concat(chunks).toString("utf8");
    let body;
    try { body = JSON.parse(raw); } catch { body = { unparsable: raw }; }
    received.push({ path: req.url, body });
    res.setHeader("content-type", "application/json");
    res.end(JSON.stringify({ ok: true, ask_user_question_disabled: disabled }));
  });
});
await new Promise((r) => server.listen(0, "127.0.0.1", r));
const port = String(server.address().port);

const ask = (questions) => JSON.stringify({ tool_name: "AskUserQuestion", tool_input: { questions } });
const sendFile = (tool_input) => JSON.stringify({ tool_name: "SendUserFile", tool_input });
const many = Array.from({ length: 12 }, (_, i) => `/tmp/f${i}.txt`);

// known: the TS hook exits 1 here (TS exit 1, C++ exit 0); fffd: see toFffd below.
// The TS exit 1 comes from an unhandled rejection although the hook contract is exit 0.
const cases = [
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Bash", tool_input: { command: "ls -la" }, permission_mode: "default", tool_use_id: "toolu_1" }) },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Edit", tool_input: { file_path: "C:\\x\\日本語.ts", n: 1.5e300, z: -0, big: 12345678901234567890 }, guard_result: null, extra: 1 }) },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_input: {} }) },
  { hook: "permission-hook", stdin: "not json" },
  { hook: "permission-hook", stdin: "[1,2]" },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Read" }), port: "" },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Read" }), port: "70000" },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Read" }), port: ` ${port} ` },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Read" }), port: `${port}.0` },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Read" }), port: `0x${Number(port).toString(16)}` },
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Grep", tool_input: { pattern: "a\u0000b\"\\\u2028\ud83d\ude00" } }) },
  { hook: "permission-hook", stdin: '{"tool_name":"Bash","tool_input":{"command":"x\\ud83dy"}}', fffd: true },
  { hook: "permission-hook", stdin: '{"tool_name":"Bash","tool_name":"Read","tool_input":{"a":1,"a":2}}' },
  { hook: "notification-hook", stdin: JSON.stringify({ hook_event_name: "Notification", message: "Claude needs your permission to use Bash", cwd: "/repo", session_id: "abc" }) },
  { hook: "notification-hook", stdin: JSON.stringify({ message: "only message" }) },
  { hook: "notification-hook", stdin: "{" },
  { hook: "notification-hook", stdin: "null", known: true },
  { hook: "notification-hook", stdin: JSON.stringify({ message: "m" }), port: "70000", known: true },
  { hook: "ask-question-hook", stdin: ask([{ question: "どれ?", options: [{ label: "A" }, { label: "B" }] }]) },
  { hook: "ask-question-hook", stdin: ask([{ question: "deny me" }]), disabled: true },
  { hook: "ask-question-hook", stdin: ask([]) },
  { hook: "ask-question-hook", stdin: JSON.stringify({ tool_name: "Bash", tool_input: { questions: [1] } }) },
  { hook: "ask-question-hook", stdin: JSON.stringify({ tool_name: "AskUserQuestion", tool_input: null }) },
  { hook: "ask-question-hook", stdin: ask([{ question: "q" }]), port: "42.5", known: true },
  { hook: "send-file-hook", stdin: sendFile({ files: ["/tmp/a.png", "rel/b.png", "C:\\Users\\x\\c.txt", "//unc/d", "/tmp/../e", "/tmp/dir/"], caption: "見て" }) },
  { hook: "send-file-hook", stdin: sendFile({ files: many, caption: "" }) },
  { hook: "send-file-hook", stdin: sendFile({ files: ["relative.txt"] }) },
  { hook: "send-file-hook", stdin: sendFile({ files: ["/tmp/big"], caption: "x".repeat(70 * 1024) }) },
  { hook: "send-file-hook", stdin: JSON.stringify({ tool_name: "SendUserFile", tool_input: [] }) },
];

const SCRUBBED_ENV = ["LICTOR_PORT", "LICTOR_SESSION_ID", "LICTOR_ACTIVE_REPOS_DIR", "CLAUDE_PROJECT_DIR", "LUDIARS_ROOT",
  "CONCORDIA_WORKSPACE_ROOT", "EXCUBITOR_ARS_ROOT", "ARS_ROOT", "LICTOR_PID", "CLAUDE_CODE_SESSION_ID"];

function run(cmd, args, c, extra = {}) {
  received = [];
  disabled = Boolean(c.disabled);
  const env = { ...process.env };
  for (const key of SCRUBBED_ENV) delete env[key];
  const p = c.port === undefined ? port : c.port;
  if (p !== null) env.LICTOR_PORT = p;
  Object.assign(env, extra.env ?? {});
  return new Promise((resolve) => {
    // spawn (not spawnSync): the fake sidecar runs in this same process.
    import("node:child_process").then(({ spawn }) => {
      const child = spawn(cmd, args, { env, cwd: extra.cwd, stdio: ["pipe", "pipe", "pipe"] });
      let stdout = "";
      child.stdout.on("data", (d) => (stdout += d));
      child.stdin.on("error", () => {});
      child.stdin.end(c.stdin);
      child.on("close", (code) => resolve({ code, stdout, received }));
    });
  });
}

// Portus' JSON parser turns a lone surrogate escape into U+FFFD; JSON.parse keeps it.
const toFffd = (v) =>
  typeof v === "string" ? v.replace(/[\ud800-\udbff](?![\udc00-\udfff])|(?<![\ud800-\udbff])[\udc00-\udfff]/g, "\ufffd")
  : Array.isArray(v) ? v.map(toFffd)
  : v && typeof v === "object" ? Object.fromEntries(Object.entries(v).map(([k, x]) => [toFffd(k), toFffd(x)]))
  : v;

let failures = 0;
let known = 0;
for (const [i, c] of cases.entries()) {
  const ts = await run(process.execPath, [tsCli, "cli", c.hook], c);
  const cpp = await run(cppBin, ["cli", c.hook], c);
  const tsReceived = c.fffd ? toFffd(ts.received) : ts.received;
  const sameIo = ts.stdout === cpp.stdout && isDeepStrictEqual(tsReceived, cpp.received);
  if (c.fffd && sameIo && ts.code === cpp.code) {
    known++;
    console.log(`known #${i} ${c.hook}: lone surrogate became U+FFFD in C++`);
    continue;
  }
  if (c.known) {
    const ok = ts.code === 1 && cpp.code === 0 && sameIo;
    known += ok ? 1 : 0;
    if (!ok) failures++;
    console.log(`${ok ? "known" : "FAIL "} #${i} ${c.hook}: ts exit ${ts.code}, cpp exit ${cpp.code}`);
    continue;
  }
  const ok = sameIo && ts.code === cpp.code;
  if (!ok) {
    failures++;
    console.log(`FAIL  #${i} ${c.hook}\n  ts : ${JSON.stringify(ts)}\n  cpp: ${JSON.stringify(cpp)}`);
  }
}
// ---- hooks that write files: each implementation gets its own identical workspace ----

function snapshot(dir) {
  const out = {};
  const walk = (rel) => {
    for (const name of readdirSync(join(dir, rel)).sort()) {
      const r = rel ? `${rel}/${name}` : name;
      if (statSync(join(dir, r)).isDirectory()) {
        out[`${r}/`] = "<dir>";
        walk(r);
      } else {
        out[r] = readFileSync(join(dir, r), "utf8");
      }
    }
  };
  walk("");
  return out;
}

const b64 = (s) => Buffer.from(s, "utf8").toString("base64url");
const SID = "0f1e2d3c-aaaa-4bbb-8ccc-123456789abc";
const mail = (text, extra = {}) => JSON.stringify({ text, source: "concordia", received_at: "2026-12-14T00:00:00.000Z", ...extra }, null, 2);
function mailbox(ws, files, delivered = 0) {
  const root = join(ws, ".lictor", "attached", SID);
  mkdirSync(join(root, "inbox"), { recursive: true });
  mkdirSync(join(root, "delivered"), { recursive: true });
  for (const [name, body] of Object.entries(files)) writeFileSync(join(root, "inbox", name), body);
  for (let i = 0; i < delivered; i++) writeFileSync(join(root, "delivered", `${String(1700000000000 + i)}-1-${i}.json`), mail(`old ${i}`));
}
const twoMails = (ws) => mailbox(ws, {
  "1765670400000-10-1.json": mail("一件目\n本文", { dropped_before: 3 }),
  "1765670400001-10-2.json": mail("second \u0007 ctrl", { source: null }),
  "1765670400002-10-3.json": "{broken",
  "1765670400003-10-4.json": JSON.stringify({ text: 1, received_at: "x" }),
  "note.txt": "not a mail",
}, 52);
const sessionInput = (sid, transcript) => JSON.stringify({ session_id: sid, transcript_path: transcript, hook_event_name: "SessionStart" });

const fileCases = [
  { hook: "session-id-hook", args: (ws) => ["--state-dir-b64", b64(join(ws, "state dir"))], env: { LICTOR_SESSION_ID: " lictor-1 " },
    stdin: sessionInput("  abc  ", " /t/x.jsonl ") },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LICTOR_ACTIVE_REPOS_DIR: join(ws, "ar") }), stdin: sessionInput("abc", "") },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", CLAUDE_PROJECT_DIR: ws, LUDIARS_ROOT: "/nonexistent" }), stdin: sessionInput("abc", "/t.jsonl") },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LUDIARS_ROOT: ws }), stdin: sessionInput("abc", null) },
  { hook: "session-id-hook", cwdIsWs: true, env: { LICTOR_SESSION_ID: "lictor-1" }, stdin: sessionInput("abc", "/t.jsonl") },
  { hook: "session-id-hook", args: (ws) => ["--state-dir-b64", "a+b"], env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LUDIARS_ROOT: ws }), stdin: sessionInput("abc", "/t") },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LUDIARS_ROOT: ws }), stdin: JSON.stringify({ session_id: 42 }) },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LUDIARS_ROOT: ws }), stdin: JSON.stringify({ session_id: "abc", transcript_path: 7 }) },
  { hook: "session-id-hook", env: (ws) => ({ LUDIARS_ROOT: ws }), stdin: sessionInput("abc", "/t") },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LUDIARS_ROOT: ws }), stdin: "null" },
  { hook: "session-id-hook", env: (ws) => ({ LICTOR_SESSION_ID: "lictor-1", LUDIARS_ROOT: ws }), stdin: "{oops" },
  { hook: "attach-deliver", args: () => ["PostToolUse"], env: (ws) => ({ LUDIARS_ROOT: ws }), setup: twoMails, stdin: JSON.stringify({ session_id: SID }) },
  { hook: "attach-deliver", args: () => ["Stop"], env: (ws) => ({ LUDIARS_ROOT: ws }), setup: twoMails, stdin: JSON.stringify({ session_id: SID }) },
  { hook: "attach-deliver", args: () => ["UserPromptSubmit"], env: (ws) => ({ ARS_ROOT: ws, CLAUDE_CODE_SESSION_ID: ` ${SID} ` }), setup: twoMails, stdin: "" },
  { hook: "attach-deliver", args: () => ["PreToolUse"], env: (ws) => ({ LUDIARS_ROOT: ws }), setup: twoMails, stdin: JSON.stringify({ session_id: SID }) },
  { hook: "attach-deliver", args: () => ["Stop"], env: (ws) => ({ LUDIARS_ROOT: ws, LICTOR_PID: "123" }), setup: twoMails, stdin: JSON.stringify({ session_id: SID }) },
  { hook: "attach-deliver", args: () => ["Stop"], env: (ws) => ({ LUDIARS_ROOT: ws, CLAUDE_CODE_SESSION_ID: SID }), setup: twoMails, stdin: "null" },
  { hook: "attach-deliver", args: () => ["Stop"], env: (ws) => ({ LUDIARS_ROOT: ws }), setup: twoMails, stdin: JSON.stringify({ session_id: "../escape" }) },
  { hook: "attach-deliver", args: () => ["PostToolUse"], env: (ws) => ({ LUDIARS_ROOT: ws }), setup: (ws) => mailbox(ws, {}, 3), stdin: JSON.stringify({ session_id: SID }) },
  { hook: "attach-deliver", args: () => ["SessionStart"], env: {}, setup: (ws) => {
      twoMails(ws);
      mkdirSync(join(ws, ".claude", "hooks"), { recursive: true });
      writeFileSync(join(ws, ".claude", "hooks", "harness-guard.mjs"), "");
      mkdirSync(join(ws, "repo", "deep"), { recursive: true });
    }, stdin: (ws) => JSON.stringify({ session_id: SID, cwd: join(ws, "repo", "deep") }) },
  { hook: "attach-deliver", args: () => ["Stop"], env: { LUDIARS_ROOT: "relative/root" }, setup: twoMails, stdin: JSON.stringify({ session_id: SID }) },
];

// The attach mailbox refuses a workspace inside the home directory, and on
// Windows os.tmpdir() is under the profile: point LICTOR_PARITY_TMP elsewhere
// (CI uses the runner temp dir) so the deliver cases exercise real delivery.
const tmpBase = process.env.LICTOR_PARITY_TMP || tmpdir();
let withOutput = 0;
let withStateFiles = 0;
const val = (v, ws) => (typeof v === "function" ? v(ws) : v);
for (const [i, c] of fileCases.entries()) {
  const results = [];
  for (const impl of ["ts", "cpp"]) {
    const ws = mkdtempSync(join(tmpBase, `lictor-parity-${impl}-`));
    const neutral = mkdtempSync(join(tmpBase, "lictor-parity-cwd-"));
    c.setup?.(ws);
    const args = ["cli", c.hook, ...(c.args?.(ws) ?? [])];
    const extra = { env: val(c.env, ws) ?? {}, cwd: c.cwdIsWs ? ws : neutral };
    const caseIo = { ...c, stdin: val(c.stdin, ws) };
    const r = impl === "ts" ? await run(process.execPath, [tsCli, ...args], caseIo, extra) : await run(cppBin, args, caseIo, extra);
    results.push({ code: r.code, stdout: r.stdout, files: snapshot(ws) });
    rmSync(ws, { recursive: true, force: true });
    rmSync(neutral, { recursive: true, force: true });
  }
  const [ts, cpp] = results;
  if (ts.stdout) withOutput++;
  if (Object.keys(ts.files).some((k) => /claude-(session|transcript)-/.test(k))) withStateFiles++;
  if (!isDeepStrictEqual(ts, cpp)) {
    failures++;
    console.log(`FAIL  file #${i} ${c.hook}\n  ts : ${JSON.stringify(ts).slice(0, 1500)}\n  cpp: ${JSON.stringify(cpp).slice(0, 1500)}`);
  }
}

server.close();
if (withOutput === 0 || withStateFiles === 0) {
  failures++;
  console.log(`FAIL  file cases never delivered mail or wrote state (temp base ${tmpBase} inside home?)`);
}
const total = cases.length + fileCases.length;
console.log(`file cases: ${withOutput} produced stdout, ${withStateFiles} wrote state files`);
console.log(`${total} cases, ${failures} failures, ${known} known divergences`);
process.exit(failures === 0 ? 0 : 1);
