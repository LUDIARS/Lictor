import http from "node:http";
import { readFileSync } from "node:fs";
import { LICTOR_NAME, LICTOR_VERSION } from "./version.js";
import { parseTaskSetArgs } from "./task-set-args.js";
import { gitCheckoutProbe, resolveTaskSetRepo } from "./task-set-repo.js";
import { resolveChatInput } from "./chat-input.js";
import { isUnknownPrSubmission, prSubmissionUnknownMessage } from "./pr-submit-outcome.js";
import { resolveSidecarPort } from "./attach/attach-port.js";
import { buildWorktreeCliRequest } from "./structor/worktree-cli-args.js";

// Allow the sidecar's upstream deadline to produce a reply before the CLI gives up.
const PR_SUBMIT_DEADLINE_MS = 120_000;
const PR_SUBMIT_RESPONSE_LOSS_CODES = new Set([
  "ABORT_ERR", "ECONNRESET", "ETIMEDOUT", "EPIPE", "ERR_STREAM_PREMATURE_CLOSE",
]);

export async function runClient(args: string[]): Promise<void> {
  const [sub, ...rest] = args;

  // `lictor cli version` must work without a sidecar — it's the same kind of
  // CLI-introspection command as `--version`, and a hook that wants to log
  // the version shouldn't fail just because no session is wrapped.
  if (sub === "version") {
    await cmdVersion(process.env.LICTOR_PORT);
    return;
  }

  // pty ラップは LICTOR_PORT を渡す。 bridge attach は claude session id から登録ファイルを引く。
  const port = resolveSidecarPort({ env: process.env, cwd: process.cwd() });
  if (!port) {
    process.stderr.write(
      "lictor cli: LICTOR_PORT not set — this command must run under `lictor claude ...`\n" +
        "(or in a Remote Control session that Lictor attached to).\n" +
        "Tip: existing Concordia hooks that bypass Lictor will keep working, but get no\n" +
        "session integration. Wrap with lictor to enable persona-aware title / chat / stat.\n",
    );
    process.exit(2);
  }

  switch (sub) {
    case "title":
      await cmdTitle(port, rest);
      return;
    case "title-auto":
      await postNoBody(port, "/v1/title/auto");
      return;
    case "rename":
      await cmdRename(port, rest);
      return;
    case "meta":
      process.stdout.write((await getText(port, "/v1/meta")) + "\n");
      return;
    case "health":
      process.stdout.write((await getText(port, "/v1/health")) + "\n");
      return;
    case "session":
      process.stdout.write((await getText(port, "/v1/concordia/session")) + "\n");
      return;
    case "chat":
      await cmdChat(port, rest);
      return;
    case "event":
      await cmdEvent(port, rest);
      return;
    case "conflicts":
      await cmdConflicts(port, rest);
      return;
    case "skill":
      await cmdSkill(port, rest);
      return;
    case "task":
      await cmdTask(port, rest);
      return;
    case "implement":
      await cmdImplement(port, rest);
      return;
    case "pr":
      await cmdPr(port, rest);
      return;
    case "wt":
      await cmdWorktree(port, rest);
      return;
    case "state":
      process.stdout.write((await getText(port, "/v1/lictor/state")) + "\n");
      return;
    case "slash":
      await cmdSlash(port, rest);
      return;
    case "keys":
      await cmdKeys(port, rest);
      return;
    case "answer":
      await cmdAnswer(port, rest);
      return;
    case "enter":
      await cmdKeys(port, ["\r"]);
      return;
    case "down":
      await cmdKeys(port, ["\x1b[B"]);
      return;
    case "up":
      await cmdKeys(port, ["\x1b[A"]);
      return;
    case "esc":
      await cmdKeys(port, ["\x1b"]);
      return;
    // Convenience shortcuts that map 1:1 onto common Claude Code slash commands.
    // Anything not covered here can be invoked as `lictor cli slash <cmd> [args]`.
    case "clear":
    case "compact":
    case "help":
    case "cost":
    case "export":
    case "init":
    case "model":
      await cmdSlash(port, [sub, ...rest]);
      return;
    default:
      process.stderr.write(
        `lictor cli: unknown subcommand '${sub ?? "(none)"}'.\n` +
          `Available: title, title-auto, rename, meta, health, session, chat, event, conflicts, skill, task, implement, pr, state, version.\n`,
      );
      process.exit(2);
  }
}

/**
 * Direct local PR submission. Unlike `implement review` this does not require
 * the session to be bound to the repository — repo_path + branch alone reach
 * Concordia's `/v1/prs/local/direct`, so a branch prepared outside the
 * implementation fast path (or by another session) can still go to review.
 */
async function cmdPr(port: string, rest: string[]): Promise<void> {
  const [op, ...more] = rest;
  if (op !== "submit") return usage("lictor cli pr submit [--repo <path>] [--branch <name>]");
  let repo = process.cwd();
  let branch: string | undefined;
  for (let i = 0; i < more.length; i++) {
    if (more[i] === "--repo" && more[i + 1]) repo = more[++i];
    else if (more[i] === "--branch" && more[i + 1]) branch = more[++i];
    else return usage("lictor cli pr submit [--repo <path>] [--branch <name>]");
  }
  const checkoutBranch = branch?.trim() ?? gitCheckoutProbe.currentBranch(repo.trim()) ?? "";
  const reconcile = () => new Error(prSubmissionUnknownMessage(
    repo.trim(), checkoutBranch === "HEAD" ? "" : checkoutBranch,
  ));
  const body = JSON.stringify({
    repo_path: repo,
    ...(branch ? { branch } : {}),
  });
  const reply = await request(port, "POST", "/v1/pr/submit", body, AbortSignal.timeout(PR_SUBMIT_DEADLINE_MS))
    .catch((error: NodeJS.ErrnoException) => {
      if (error.code && PR_SUBMIT_RESPONSE_LOSS_CODES.has(error.code)) throw reconcile();
      throw error;
    });
  if (isUnknownPrSubmission(reply.status, reply.body)) throw reconcile();
  process.stdout.write(checkPostReply(reply) + "\n");
}

const WT_USAGE = "lictor cli wt <add <repo> <path> <branch> | remove <path> | prune <repo> | link-deps <worktree> | branch-remove <repo> <branch>>";

/**
 * worktree の作成・片付けを sidecar 経由で Structor に任せる。 相対パスはこのコマンドの
 * cwd から絶対パスにして渡す (sidecar の cwd に左右されない)。 断られたら理由を表示して
 * exit 3 (Structor と同じ)。 別の手段でやり直さない。
 */
async function cmdWorktree(port: string, rest: string[]): Promise<void> {
  const payload = buildWorktreeCliRequest(rest, process.cwd());
  if (!payload) return usage(WT_USAGE);
  const reply = await request(port, "POST", "/v1/worktree", JSON.stringify(payload));
  process.stdout.write(reply.body + "\n");
  if (reply.status === 200) return;
  process.exitCode = reply.status === 409 ? 3 : reply.status === 400 ? 2 : 1;
}

async function cmdImplement(port: string, rest: string[]): Promise<void> {
  const [op, ...more] = rest;
  if (op === "begin") {
    let cwd = process.cwd();
    let task = "";
    for (let i = 0; i < more.length; i++) {
      if (more[i] === "--cwd" && more[i + 1]) cwd = more[++i];
      else if (more[i] === "--task" && more[i + 1]) task = more[++i];
      else return usage("lictor cli implement begin [--cwd <path>] --task <text>");
    }
    if (!task) return usage("lictor cli implement begin [--cwd <path>] --task <text>");
    process.stdout.write((await postJsonText(port, "/v1/implementation-tools/bind", { cwd, task })) + "\n");
    return;
  }
  if (op === "service") {
    const serviceCode = more[0];
    const action = more[1];
    if (!serviceCode || (action !== "start" && action !== "stop" && action !== "restart")) {
      return usage("lictor cli implement service <code> <start|stop|restart> [--note <text>]");
    }
    let note: string | undefined;
    if (more.length > 2) {
      if (more[2] !== "--note" || !more[3] || more.length > 4) {
        return usage("lictor cli implement service <code> <start|stop|restart> [--note <text>]");
      }
      note = more[3];
    }
    process.stdout.write((await postJsonText(port, "/v1/implementation-tools/service", {
      service_code: serviceCode,
      action,
      ...(note ? { note } : {}),
    })) + "\n");
    return;
  }
  if (op === "review" && more.length === 0) {
    process.stdout.write((await postJsonText(port, "/v1/implementation-tools/review", {})) + "\n");
    return;
  }
  usage("lictor cli implement <begin|service|review>");
}

function usage(message: string): void {
  process.stderr.write(`usage: ${message}\n`);
  process.exitCode = 2;
}

async function cmdVersion(port: string | undefined): Promise<void> {
  // 1) Wrapped session: ask the sidecar for the running version. Useful when
  //    the user has multiple lictor installs (npm link / global vs dev) and
  //    wants to verify which one this session is actually running.
  // 2) Standalone: fall back to the local CLI's version so this command never
  //    fails — `lictor cli version` should behave like `--version` from any
  //    context, including hooks that just want to log the version string.
  if (port) {
    try {
      const reply = await getText(port, "/v1/version");
      process.stdout.write(reply + "\n");
      return;
    } catch {
      // Sidecar exists but version endpoint failed (old sidecar / network).
      // Fall through to local version rather than crashing.
    }
  }
  process.stdout.write(JSON.stringify({ name: LICTOR_NAME, version: LICTOR_VERSION }) + "\n");
}

async function cmdKeys(port: string, rest: string[]): Promise<void> {
  const data = rest.join(" ");
  if (!data) {
    process.stderr.write("usage: lictor cli keys <data>\n");
    process.exit(2);
  }
  const reply = await postJsonText(port, "/v1/keys", { data });
  process.stdout.write(reply + "\n");
}

async function cmdAnswer(port: string, rest: string[]): Promise<void> {
  const n = Number(rest[0]);
  if (!Number.isInteger(n) || n < 1) {
    process.stderr.write("usage: lictor cli answer <choice-index (1-based)>\n");
    process.exit(2);
  }
  const escapeFirst = rest.includes("--escape");
  const payload: { choice: number; escape_first?: boolean } = { choice: n };
  if (escapeFirst) payload.escape_first = true;
  const reply = await postJsonText(port, "/v1/answer", payload);
  process.stdout.write(reply + "\n");
}

async function cmdSlash(port: string, rest: string[]): Promise<void> {
  const cmd = rest[0];
  if (!cmd) {
    process.stderr.write("usage: lictor cli slash <cmd> [args...]\n");
    process.exit(2);
  }
  const args = rest.slice(1).join(" ");
  const payload: { cmd: string; args?: string } = { cmd };
  if (args) payload.args = args;
  const reply = await postJsonText(port, "/v1/slash", payload);
  process.stdout.write(reply + "\n");
}

async function cmdTask(port: string, rest: string[]): Promise<void> {
  const [op, ...more] = rest;
  if (op === "get" || op === undefined) {
    process.stdout.write((await getText(port, "/v1/lictor/task")) + "\n");
    return;
  }
  if (op !== "set") {
    process.stderr.write(`lictor cli task: unknown op '${op}'. Use get | set [--repo <checkout>] [--branch <b>] [--desc <text>].\n`);
    process.exit(2);
  }
  const parsed = parseTaskSetArgs(more, process.cwd());
  if (!parsed.ok) {
    if (parsed.help) {
      process.stdout.write(parsed.usage + "\n");
      return;
    }
    process.stderr.write(parsed.error + "\n");
    process.exit(2);
  }
  const checked = resolveTaskSetRepo(parsed.payload, gitCheckoutProbe);
  if (!checked.ok) {
    process.stderr.write(checked.error + "\n");
    process.exit(2);
  }
  const reply = await postJsonText(port, "/v1/lictor/task", checked.payload);
  process.stdout.write(reply + "\n");
}

async function cmdSkill(port: string, rest: string[]): Promise<void> {
  const [op, ...more] = rest;
  if (!op || op === "list") {
    process.stdout.write((await getText(port, "/v1/skill")) + "\n");
    return;
  }
  if (op === "set") {
    const name = more[0];
    const file = more[1];
    if (!name || !file) {
      process.stderr.write("usage: lictor cli skill set <name> <markdown-file>\n");
      process.exit(2);
    }
    let content: string;
    try {
      content = readFileSync(file, "utf8");
    } catch (err) {
      process.stderr.write(`lictor cli skill set: cannot read ${file}: ${(err as Error).message}\n`);
      process.exit(2);
    }
    await postJson(port, "/v1/skill", { name, content });
    return;
  }
  if (op === "delete" || op === "rm") {
    const name = more[0];
    if (!name) {
      process.stderr.write("usage: lictor cli skill delete <name>\n");
      process.exit(2);
    }
    const { status, body } = await request(port, "DELETE", `/v1/skill/${encodeURIComponent(name)}`);
    process.stdout.write(body + "\n");
    if (status !== 200) process.exit(1);
    return;
  }
  process.stderr.write(
    `lictor cli skill: unknown op '${op}'. Use list | set <name> <file> | delete <name>.\n`,
  );
  process.exit(2);
}

async function cmdTitle(port: string, rest: string[]): Promise<void> {
  const text = rest.join(" ");
  if (!text) {
    process.stderr.write("usage: lictor cli title <text>\n");
    process.exit(2);
  }
  await postJson(port, "/v1/title", { text });
}

async function cmdRename(port: string, rest: string[]): Promise<void> {
  const text = rest.join(" ");
  if (!text) {
    process.stderr.write("usage: lictor cli rename <text>\n");
    process.exit(2);
  }
  await postJson(port, "/v1/rename", { text });
}

async function cmdChat(port: string, rest: string[]): Promise<void> {
  const input = resolveChatInput(rest);
  if ("error" in input) {
    process.stderr.write(`lictor cli chat: ${input.error}\n` +
      "usage: lictor cli chat <channel> <text...> | <channel> --text-file <path>\n");
    process.exit(2);
  }
  const reply = await postJsonText(port, "/v1/chat", input);
  process.stdout.write(reply + "\n");
}

async function cmdEvent(port: string, rest: string[]): Promise<void> {
  const kind = rest[0];
  if (!kind) {
    process.stderr.write("usage: lictor cli event <kind> [json-payload]\n");
    process.exit(2);
  }
  let payload: unknown = undefined;
  if (rest[1]) {
    try {
      payload = JSON.parse(rest.slice(1).join(" "));
    } catch (err) {
      process.stderr.write(`lictor cli event: payload must be valid JSON (${(err as Error).message})\n`);
      process.exit(2);
    }
  }
  const reply = await postJsonText(port, "/v1/event", { kind, payload });
  process.stdout.write(reply + "\n");
}

async function cmdConflicts(port: string, rest: string[]): Promise<void> {
  const params = new URLSearchParams();
  if (rest[0]) params.set("repo", rest[0]);
  if (rest[1]) params.set("branch", rest[1]);
  const qs = params.toString();
  const path = qs ? `/v1/conflicts?${qs}` : "/v1/conflicts";
  process.stdout.write((await getText(port, path)) + "\n");
}

function postJson(port: string, path: string, payload: unknown): Promise<void> {
  const body = JSON.stringify(payload);
  return request(port, "POST", path, body).then(({ status, body: text }) => {
    if (status !== 200) throw new Error(`HTTP ${status}: ${text}`);
  });
}

function postJsonText(port: string, path: string, payload: unknown): Promise<string> {
  const body = JSON.stringify(payload);
  return request(port, "POST", path, body).then(checkPostReply);
}

function checkPostReply({ status, body }: ResponseLite): string {
  if (status !== 200) throw new Error(`HTTP ${status}: ${body}`);
  return body;
}

function postNoBody(port: string, path: string): Promise<void> {
  return request(port, "POST", path).then(({ status, body }) => {
    if (status !== 200) throw new Error(`HTTP ${status}: ${body}`);
  });
}

function getText(port: string, path: string): Promise<string> {
  return request(port, "GET", path).then(({ status, body }) => {
    if (status !== 200) throw new Error(`HTTP ${status}: ${body}`);
    return body;
  });
}

interface ResponseLite {
  status: number;
  body: string;
}

function request(
  port: string,
  method: string,
  path: string,
  body?: string,
  signal?: AbortSignal,
): Promise<ResponseLite> {
  return new Promise((resolve, reject) => {
    const req = http.request(
      {
        hostname: "127.0.0.1",
        port: Number(port),
        path,
        method,
        signal,
        headers:
          body !== undefined
            ? {
                "content-type": "application/json",
                "content-length": Buffer.byteLength(body),
              }
            : undefined,
      },
      (res) => {
        const chunks: Buffer[] = [];
        res.on("error", reject);
        res.on("data", (c: Buffer) => chunks.push(c));
        res.on("end", () => {
          resolve({ status: res.statusCode ?? 0, body: Buffer.concat(chunks).toString("utf8") });
        });
      },
    );
    req.on("error", reject);
    if (body !== undefined) req.end(body);
    else req.end();
  });
}
