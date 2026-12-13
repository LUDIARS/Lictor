// Differential test: run each hook from the TypeScript build (dist/cli.js) and
// from the C++ prototype with the same stdin and LICTOR_PORT, against one fake
// sidecar, and compare what reached the sidecar, stdout and the exit code.
//   npm run build && node cpp/tests/hook-parity.mjs <path to lictor-cpp>
import { createServer } from "node:http";
import { isDeepStrictEqual } from "node:util";
import { fileURLToPath } from "node:url";

const cppBin = process.argv[2];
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
  { hook: "permission-hook", stdin: JSON.stringify({ tool_name: "Bash", tool_input: { command: "ls -la" }, permission_mode: "default" }) },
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

function run(cmd, args, c) {
  received = [];
  disabled = Boolean(c.disabled);
  const env = { ...process.env };
  delete env.LICTOR_PORT;
  const p = c.port === undefined ? port : c.port;
  if (p !== null) env.LICTOR_PORT = p;
  return new Promise((resolve) => {
    // spawn (not spawnSync): the fake sidecar runs in this same process.
    import("node:child_process").then(({ spawn }) => {
      const child = spawn(cmd, args, { env, stdio: ["pipe", "pipe", "pipe"] });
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
server.close();
console.log(`${cases.length} cases, ${failures} failures, ${known} known divergences`);
process.exit(failures === 0 ? 0 : 1);
