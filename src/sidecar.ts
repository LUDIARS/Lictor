import http from "node:http";
import type { AddressInfo } from "node:net";
import { resetTitle, setTitle } from "./osc.js";
import { LICTOR_NAME, LICTOR_VERSION } from "./version.js";
import type { Meta } from "./meta.js";
import type { ConcordiaClient } from "./concordia.js";
import { ImplementationBindProxyError, unknownImplementationBind } from "./implementation-bind.js";
import { PrSubmissionUnknownError } from "./pr-submit-proxy.js";
import { ReportNotFoundError } from "./report-append-error.js";
import type { SessionCollaboration } from "./session-collaboration.js";
import { CollaborationError } from "./collaboration-transport.js";
import { sanitizeDelegationPrompt } from "./delegation-inject.js";
import type { SkillInjector } from "./skill-injector.js";
import { PENDING_STAT_INSTRUCTIONS_PATH, type PendingStatInstructions } from "./pending-stat-instructions.js";
import type { NotifyState } from "./event-reactor.js";
import type { ConflictState } from "./conflict-watcher.js";
import type { TaskState } from "./task-relay.js";
import { relayTask } from "./task-relay.js";
import { relayWorkingTarget } from "./working-target-relay.js";
import { fsRead, fsList, fsGrep } from "./fs-rpc.js";
import type { TranscriptReadResult } from "./transcript-tail.js";
import { extractPendingQuestions, postPendingQuestion } from "./ask-question-relay.js";
import { parseShutdownRequest, type SessionShutdown } from "./session-shutdown.js";
import { applyRuntimeModelEffort } from "./runtime-model-effort.js";
import { parseWorktreeRequest, structorArgs } from "./structor/worktree-request.js";
import { httpStatusFor, runStructor } from "./structor/structor-runner.js";
import type { PermissionHold } from "./permission-hold.js";
import { writePermissionLog } from "./permission-log.js";
import type { PermissionPendingBuffer, PermissionObservation } from "./permission-pending.js";
import type { PermissionAuditWriter } from "./permission-audit.js";
import { PermissionRuntime } from "./permission-runtime.js";
import { requestRefusal } from "./request-guard.js";
import {
  buildSendFileFallbackText,
  buildSendFileText,
  describeSendFileRelayFailure,
  extractSendFileRelay,
} from "./send-file-relay.js";

export interface TitleState {
  manualOverride: string | null;
}

export interface SidecarContext {
  meta: Meta;
  titleState: TitleState;
  concordia: ConcordiaClient | null;
  sessionId: string | null;
  roleLabel: string | null;
  injector: SkillInjector | null;
  pendingStatInstructions?: PendingStatInstructions;
  /**
   * Writes raw bytes to the wrapped claude's pty stdin. Set by wrap.ts after
   * the pty is spawned; null when the sidecar is started without a pty (e.g.
   * the smoke-sidecar.mjs harness or local-server.mjs). Endpoints that
   * require keystroke injection (`/v1/rename`, future `/v1/keys`) must 503
   * when this is null.
   */
  ptyWriter: ((data: string) => void) | null;
  /**
   * v0.4 live state mutated by background cron + WS event reactor. Always
   * provided (default zero values) so handlers don't have to null-check.
   */
  notifyState: NotifyState;
  conflictState: ConflictState;
  taskState: TaskState;
  /**
   * Notification 起点の許可カードで待っている要求。 key は request_id。
   * hook は掴まないので、 回答は HTTP 応答ではなく TUI への打鍵で届ける。
   */
  notificationPermissions?: Map<string, PermissionObservation>;
  /** 直近の PreToolUse 観測 (Notification と突き合わせる材料)。 未指定なら既定を作る。 */
  permissionPending?: PermissionPendingBuffer;
  /** 許可の画面が開いている間、 届いた文を止める所。 pty を包んでいないなら無い。 */
  permissionHold?: PermissionHold | null;
  /** 許可監査の書き出し先。 未指定なら state dir 配下へ日付ごとに追記する。 */
  permissionAudit?: PermissionAuditWriter;
  /**
   * この起動で `--disallowedTools AskUserQuestion` を付けたか
   * ({@link ../ask-marker-activation.js askUserQuestionDisableArgs} の結果)。
   *
   * PreToolUse hook (`lictor cli ask-question-hook`) はこの値を見て、 質問を
   * Concordia へ流したうえで **picker を開かせずにツールを deny** する。 deny の
   * 文面で 「質問は既にユーザへ送った / 回答は通常のメッセージで届く」 と伝えることで、
   * モデルが ask マーカーで同じことを聞き直して質問カードが 2 枚出るのを防ぐ。
   * 未指定は false (= 従来どおり picker を開く)。
   */
  askUserQuestionDisabled?: boolean;
  /**
   * v0.8 active-repo relay — ホスト PostToolUse hook が `<state-dir>/active-
   * repos-<claude-sid>.txt` に書き込んだ repo root を読み取って Concordia に
   * 反映する. `lastActive` は前回 push 済の repo path、 `lastList` は前回観測
   * された全 repo. 60s ループの pollLiveState で diff 比較に使う.
   */
  activeRepoState: {
    lastActive: string | null;
    lastList: string[];
  };
  /**
   * Claude session UUID resolver. transcript-tail が JSONL を発見した時点で
   * 真値を返す. それ以前 (or transcript-tail 未起動 / failed) は null.
   * active-repos-watcher が state file を引くのに使う.
   */
  getClaudeSessionId: (() => string | null) | null;
  /**
   * 直近 transcript を引く reader. wrap.ts が transcript-tail handle の
   * `readRecent` を束ねて差す. transcript-tail 未起動 (concordia null /
   * pty 無し harness) のときは null で、 `GET /v1/transcript` は 503 を返す.
   */
  getTranscript: ((limit: number, raw: boolean) => TranscriptReadResult) | null;
  /**
   * `POST /v1/repin` の実体。 transcript-tail handle の forceRediscover を束ねて差す。
   * /clear なしで relay を生 transcript へ束縛し直す (stall からの手動復帰 / Concordia の
   * re-pin Reaction-Workflow から叩かれる)。 transcript-tail 未起動なら null → 503。
   */
  repinTranscript: (() => { ok: boolean; path: string | null }) | null;
  /**
   * ラップ中の AI プロセス (node-pty child) を強制終了するコールバック。
   * wrap.ts が pty spawn 後にセットする。pty 無し harness では null。
   * Concordia の session DELETE が force-exit を要求したときに使う。
   */
  forceExit: (() => void) | null;
  /**
   * session-end 後の「猶予付き終了」。即 kill せず、transcript が idleMs 無活動に
   * なってから kill する (= session-log 保存の途中で殺さない)。wrap.ts がセット。
   * `immediate: true` で従来の即時 kill。pty 無し harness では null。
   */
  requestGracefulExit: ((opts?: { immediate?: boolean }) => void) | null;
  shutdown?: SessionShutdown | null;
  collaboration?: SessionCollaboration | null;
}

export interface Sidecar {
  port: number;
  close: () => void;
}

export async function startSidecar(ctx: SidecarContext): Promise<Sidecar> {
  const permissions = createPermissionRuntime(ctx);
  const server = http.createServer((req, res) => {
    const remote = req.socket.remoteAddress ?? "";
    if (remote !== "127.0.0.1" && remote !== "::1" && remote !== "::ffff:127.0.0.1") {
      res.writeHead(403);
      res.end('{"error":"loopback only"}');
      return;
    }
    const refusal = requestRefusal(req.headers);
    if (refusal) return writeJson(res, 403, { error: refusal });

    void handle(req, res, ctx, permissions).catch((err) => {
      writeJson(res, 500, { error: err instanceof Error ? err.message : String(err) });
    });
  });

  return new Promise((resolve, reject) => {
    server.once("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const addr = server.address() as AddressInfo | null;
      if (!addr) {
        reject(new Error("failed to bind sidecar"));
        return;
      }
      resolve({
        port: addr.port,
        close: () => {
          // 停止後に届いた回答で pty へ打鍵しない (投稿済みカードも捨てる)。
          permissions.dispose();
          try {
            server.close();
          } catch {
            // best-effort
          }
        },
      });
    });
  });
}

async function handle(
  req: http.IncomingMessage,
  res: http.ServerResponse,
  ctx: SidecarContext,
  permissions: PermissionRuntime,
): Promise<void> {
  const url = req.url ?? "";
  const method = req.method ?? "GET";

  if (method === "GET" && url.startsWith(PENDING_STAT_INSTRUCTIONS_PATH)) {
    const instructions = ctx.pendingStatInstructions?.get(url.slice(PENDING_STAT_INSTRUCTIONS_PATH.length));
    if (instructions === undefined) return writeJson(res, 404, { error: "stat_instructions_not_found" });
    return writeJson(res, 200, { instructions });
  }

  if (url === "/v1/collaboration" || url === "/v1/collaboration/message" || url === "/v1/collaboration/answer") {
    if (!ctx.concordia || !ctx.sessionId || !ctx.collaboration) {
      return writeJson(res, 503, { error: "collaboration_unavailable" });
    }
    if (method === "GET" && url === "/v1/collaboration") {
      return writeJson(res, 200, ctx.collaboration.snapshot());
    }
    if (method !== "POST" || url === "/v1/collaboration") return writeJson(res, 405, { error: "method_not_allowed" });
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const input = body.value;
    if (!input || typeof input !== "object" || Array.isArray(input)) return writeJson(res, 400, { error: "invalid_body" });
    const payload = input as Record<string, unknown>;
    const answer = url.endsWith("/answer");
    const keys = answer ? ["run_id", "question_id", "text", "answer_index"] : ["run_id", "text"];
    const indexed = answer && payload.answer_index !== undefined;
    if (Object.keys(payload).some(key => !keys.includes(key))
      || typeof payload.run_id !== "string" || !payload.run_id.trim() || payload.run_id.length > 128
      || (indexed ? payload.text !== undefined || !Number.isSafeInteger(payload.answer_index) || Number(payload.answer_index) < 0
        : typeof payload.text !== "string" || !payload.text.trim() || payload.text.length > 16_000)
      || (answer && (!Number.isSafeInteger(payload.question_id) || Number(payload.question_id) <= 0))) {
      return writeJson(res, 400, { error: "invalid_collaboration_request" });
    }
    const safeText = indexed ? "" : sanitizeDelegationPrompt(payload.text as string);
    if (!indexed && !safeText.trim()) return writeJson(res, 400, { error: "empty_collaboration_text" });
    try {
      const result = answer
        ? await ctx.collaboration.answer(payload.run_id, payload.question_id as number, indexed ? payload.answer_index as number : safeText)
        : await ctx.collaboration.message(payload.run_id, safeText);
      return writeJson(res, 200, result);
    } catch (error) {
      return writeJson(res, error instanceof CollaborationError ? error.status : 502,
        { error: error instanceof CollaborationError ? error.message : "collaboration_outcome_unknown" });
    }
  }

  if (method === "GET" && url === "/v1/health") {
    writeJson(res, 200, { ok: true });
    return;
  }

  // AIFormat RULE_SRE §2 の決まった形。 EXCUBITOR_SERVICE_VERSION は読まない: Lictor は Cc などが起こす
  // 子プロセスなので、 親のサービスの版を受け継いでいることがある。
  if (method === "GET" && url === "/api/health") {
    writeJson(res, 200, { ok: true, service: LICTOR_NAME, version: LICTOR_VERSION });
    return;
  }

  if (method === "GET" && url === "/v1/version") {
    writeJson(res, 200, { name: LICTOR_NAME, version: LICTOR_VERSION });
    return;
  }

  if (method === "GET" && url === "/v1/meta") {
    writeJson(res, 200, ctx.meta);
    return;
  }

  if (method === "GET" && url === "/v1/concordia/session") {
    writeJson(res, 200, {
      session_id: ctx.sessionId,
      persona: ctx.meta.persona,
      role_label: ctx.roleLabel,
      concordia_enabled: ctx.concordia !== null,
      // Lictor が握る Discord channel ID 群 (spec/discord-lictor-relay.md)。
      // null = 未取得 / Concordia 無効 / channel 未作成。
      discord: ctx.meta.discord,
    });
    return;
  }

  if (method === "POST" && url === "/v1/title") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const text = (body.value as { text?: unknown }).text;
    if (typeof text !== "string") {
      return writeJson(res, 400, { error: "body.text (string) is required" });
    }
    ctx.titleState.manualOverride = text;
    setTitle(text);
    writeJson(res, 200, { ok: true });
    return;
  }

  if (method === "POST" && url === "/v1/title/auto") {
    // Caller asks lictor to drop the manual override and resume auto title.
    ctx.titleState.manualOverride = null;
    resetTitle();
    writeJson(res, 200, { ok: true });
    return;
  }

  if (method === "POST" && url === "/v1/keys") {
    if (!ctx.ptyWriter) {
      return writeJson(res, 503, { error: "pty not available — sidecar not wrapping a claude session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const data = (body.value as { data?: unknown }).data;
    if (typeof data !== "string") {
      return writeJson(res, 400, { error: "body.data (string) is required" });
    }
    const safe = sanitizeKeySeq(data);
    if (!safe) {
      return writeJson(res, 400, { error: "data is empty after sanitization" });
    }
    ctx.ptyWriter(safe);
    writeJson(res, 200, { ok: true, sent_bytes: Buffer.byteLength(safe, "utf8") });
    return;
  }

  if (method === "POST" && url === "/v1/answer") {
    if (!ctx.ptyWriter) {
      return writeJson(res, 503, { error: "pty not available — sidecar not wrapping a claude session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { choice?: unknown; escape_first?: unknown };
    if (typeof payload.choice !== "number") {
      return writeJson(res, 400, { error: "body.choice (number ≥ 1) is required" });
    }
    try {
      const seq = buildAnswerSequence(payload.choice, payload.escape_first === true);
      ctx.ptyWriter(seq);
      writeJson(res, 200, { ok: true, choice: payload.choice });
    } catch (err) {
      writeJson(res, 400, { error: (err as Error).message });
    }
    return;
  }

  if (method === "POST" && url === "/v1/slash") {
    if (!ctx.ptyWriter) {
      return writeJson(res, 503, {
        error: "pty not available — sidecar not wrapping a claude session",
      });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    if (ctx.permissionHold?.isOpen()) return writeJson(res, 409, { error: PERMISSION_PENDING });
    const payload = body.value as { cmd?: unknown; args?: unknown };
    if (typeof payload.cmd !== "string") {
      return writeJson(res, 400, { error: "body.cmd (string) is required" });
    }
    const cmd = sanitizeSlashCmd(payload.cmd);
    if (!cmd) {
      return writeJson(res, 400, {
        error: "cmd must match ^[a-z][a-z0-9-]{0,40}$ (claude slash command grammar)",
      });
    }
    let line: string;
    if (payload.args === undefined || payload.args === null || payload.args === "") {
      line = `/${cmd}\r`;
    } else if (typeof payload.args !== "string") {
      return writeJson(res, 400, { error: "body.args must be a string when provided" });
    } else {
      const args = sanitizeRenameArg(payload.args);
      line = args ? `/${cmd} ${args}\r` : `/${cmd}\r`;
    }
    ctx.ptyWriter(line);
    writeJson(res, 200, { ok: true, sent: line.trimEnd() });
    return;
  }

  if (method === "POST" && url === "/v1/runtime/model-effort") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    if (ctx.permissionHold?.isOpen()) return writeJson(res, 409, { error: PERMISSION_PENDING });
    const payload = body.value as { model?: unknown; effort?: unknown };
    if (typeof payload.model !== "string" || typeof payload.effort !== "string") {
      return writeJson(res, 400, { error: "body.model and body.effort (string) are required" });
    }
    const result = await applyRuntimeModelEffort({
      provider: ctx.meta.provider,
      request: { model: payload.model, effort: payload.effort },
      write: ctx.ptyWriter,
    });
    if (!result.ok) {
      return writeJson(res, result.status, {
        error: result.error,
        ...(result.message ? { message: result.message } : {}),
      });
    }
    writeJson(res, result.status, { ok: true, message: result.message });
    return;
  }

  if (method === "POST" && url === "/v1/rename") {
    if (!ctx.ptyWriter) {
      return writeJson(res, 503, { error: "pty not available — sidecar not wrapping a claude session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const text = (body.value as { text?: unknown }).text;
    if (typeof text !== "string") {
      return writeJson(res, 400, { error: "body.text (string) is required" });
    }
    const sanitized = sanitizeRenameArg(text);
    if (!sanitized) {
      return writeJson(res, 400, { error: "text is empty after sanitization" });
    }
    if (ctx.permissionHold?.isOpen()) return writeJson(res, 409, { error: PERMISSION_PENDING });
    // \r is what TUIs (incl. claude in raw mode) treat as Enter. We send the
    // full slash command as one write so claude's input parser sees an atomic
    // submission; partial writes would race with user keystrokes.
    ctx.ptyWriter(`/rename ${sanitized}\r`);
    writeJson(res, 200, { ok: true, sent: sanitized });
    return;
  }

  if (method === "POST" && url === "/v1/chat") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as {
      channel?: unknown;
      text?: unknown;
      author_label?: unknown;
      scope?: unknown;
      in_reply_to?: unknown;
      attachment_paths?: unknown;
    };
    if (typeof payload.channel !== "string" || typeof payload.text !== "string") {
      return writeJson(res, 400, { error: "channel and text (string) required" });
    }
    const authorLabel =
      typeof payload.author_label === "string" && payload.author_label.length > 0
        ? payload.author_label
        : defaultAuthorLabel(ctx);
    const attachmentPaths =
      Array.isArray(payload.attachment_paths) &&
      payload.attachment_paths.every((p) => typeof p === "string")
        ? (payload.attachment_paths as string[])
        : undefined;
    // identity (session_id / author_label) と送信先 channel ID は sidecar が
    // authoritative に刻印する。AI/skill は channel 名と中身しか渡さないので
    // 別 session へのなりすまし (返信混線) が原理的に起きない。
    const reply = await ctx.concordia.chat({
      channel: payload.channel,
      text: payload.text,
      author_label: authorLabel,
      session_id: ctx.sessionId,
      scope: typeof payload.scope === "string" ? payload.scope : undefined,
      in_reply_to: typeof payload.in_reply_to === "number" ? payload.in_reply_to : undefined,
      discord_channel_id: resolveDiscordChannelId(ctx, payload.channel),
      ...(attachmentPaths ? { attachment_paths: attachmentPaths } : {}),
    });
    writeJson(res, 200, reply);
    return;
  }

  if (method === "POST" && url === "/v1/report") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { monologue?: unknown; role?: unknown };
    if (typeof payload.monologue !== "string" || payload.monologue.length === 0) {
      return writeJson(res, 400, { error: "monologue (string) required" });
    }
    // session_id は sidecar が authoritative に刻印 (AI に session_id を
    // 名乗らせない = 別 session の report への誤追記を防ぐ)。
    const role =
      typeof payload.role === "string" && payload.role.length > 0
        ? payload.role
        : (ctx.meta.persona?.name as string | undefined) ?? ctx.roleLabel ?? "lictor";
    try {
      const reply = await ctx.concordia.reportAppend(ctx.sessionId, {
        role,
        monologue: payload.monologue,
      });
      writeJson(res, 200, reply);
    } catch (error) {
      if (!(error instanceof ReportNotFoundError)) throw error;
      writeJson(res, 404, { error: "report_not_found" });
    }
    return;
  }

  if (method === "POST" && url === "/v1/event") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { kind?: unknown; payload?: unknown; ts?: unknown };
    if (typeof payload.kind !== "string") {
      return writeJson(res, 400, { error: "kind (string) required" });
    }
    const reply = await ctx.concordia.event(ctx.sessionId, {
      kind: payload.kind,
      payload: payload.payload,
      ts: typeof payload.ts === "number" ? payload.ts : undefined,
    });
    writeJson(res, 200, reply);
    return;
  }

  if (method === "GET" && url === "/v1/skill") {
    if (!ctx.injector) return writeJson(res, 503, { error: "skill injector not initialized" });
    writeJson(res, 200, {
      session_dir: ctx.injector.sessionDir,
      skills_dir: ctx.injector.skillsDir,
      skills: ctx.injector.list(),
    });
    return;
  }

  if (method === "POST" && url === "/v1/skill") {
    if (!ctx.injector) return writeJson(res, 503, { error: "skill injector not initialized" });
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { name?: unknown; content?: unknown };
    if (typeof payload.name !== "string" || typeof payload.content !== "string") {
      return writeJson(res, 400, { error: "name and content (string) required" });
    }
    try {
      ctx.injector.writeSkill(payload.name, payload.content);
      writeJson(res, 200, { ok: true });
    } catch (err) {
      writeJson(res, 400, { error: (err as Error).message });
    }
    return;
  }

  if (method === "DELETE" && url.startsWith("/v1/skill/")) {
    if (!ctx.injector) return writeJson(res, 503, { error: "skill injector not initialized" });
    const name = decodeURIComponent(url.slice("/v1/skill/".length));
    const ok = ctx.injector.deleteSkill(name);
    writeJson(res, ok ? 200 : 404, { ok });
    return;
  }

  if (method === "POST" && url === "/v1/lictor/task") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { branch?: unknown; desc?: unknown };
    const branch =
      payload.branch === undefined || payload.branch === null
        ? undefined
        : typeof payload.branch === "string"
          ? payload.branch
          : undefined;
    const desc =
      payload.desc === undefined || payload.desc === null
        ? undefined
        : typeof payload.desc === "string"
          ? payload.desc
          : undefined;
    if (branch === undefined && desc === undefined) {
      return writeJson(res, 400, { error: "at least one of branch or desc must be a string" });
    }
    const repo = typeof (payload as { repo?: unknown }).repo === "string" ? (payload as { repo: string }).repo : undefined;
    // --repo: 先頭の登録は変えずに checkout の登録を足す。branch はその checkout のもので、先頭の branch には入れない。
    if (repo !== undefined) {
      const added = await relayWorkingTarget({ client: ctx.concordia, sessionId: ctx.sessionId, repo, branch });
      if (!added.ok) return writeJson(res, added.status, { error: added.error });
      if (desc !== undefined) {
        ctx.taskState = await relayTask({ client: ctx.concordia, sessionId: ctx.sessionId, injector: ctx.injector,
          state: ctx.taskState, desc, source: "explicit" });
      }
      writeJson(res, 200, { ok: true, task: ctx.taskState, registration: added.registration });
      return;
    }
    const next = await relayTask({
      client: ctx.concordia,
      sessionId: ctx.sessionId,
      injector: ctx.injector,
      state: ctx.taskState,
      branch,
      desc,
      source: "explicit",
    });
    ctx.taskState = next;
    writeJson(res, 200, { ok: true, task: next });
    return;
  }

  if (method === "GET" && url === "/v1/lictor/task") {
    writeJson(res, 200, ctx.taskState);
    return;
  }

  if (method === "GET" && url === "/v1/lictor/state") {
    writeJson(res, 200, {
      notify: ctx.notifyState,
      conflict: ctx.conflictState,
      task: ctx.taskState,
    });
    return;
  }

  if (method === "POST" && url === "/v1/implementation-tools/bind") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { cwd?: unknown; task?: unknown };
    if (
      typeof payload.cwd !== "string" ||
      payload.cwd.trim().length === 0 ||
      typeof payload.task !== "string" ||
      payload.task.trim().length === 0
    ) {
      return writeJson(res, 400, { error: "non-empty cwd and task (string) required" });
    }
    try {
      writeJson(res, 200, await ctx.concordia.bindImplementation(ctx.sessionId, {
        cwd: payload.cwd,
        task: payload.task,
      }));
    } catch (error) {
      const failure = error instanceof ImplementationBindProxyError ? error : unknownImplementationBind();
      writeJson(res, failure.status, failure.body);
    }
    return;
  }

  if (method === "POST" && url === "/v1/implementation-tools/service") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { service_code?: unknown; action?: unknown; note?: unknown };
    if (typeof payload.service_code !== "string" || payload.service_code.trim().length === 0) {
      return writeJson(res, 400, { error: "non-empty service_code (string) required" });
    }
    if (payload.action !== "start" && payload.action !== "stop" && payload.action !== "restart") {
      return writeJson(res, 400, { error: "action must be start, stop, or restart" });
    }
    if (payload.note !== undefined && typeof payload.note !== "string") {
      return writeJson(res, 400, { error: "note must be a string when provided" });
    }
    writeJson(res, 200, await ctx.concordia.controlImplementationService(ctx.sessionId, {
      service_code: payload.service_code,
      action: payload.action,
      ...(typeof payload.note === "string" ? { note: payload.note } : {}),
    }));
    return;
  }

  if (method === "POST" && url === "/v1/implementation-tools/review") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    writeJson(res, 200, await ctx.concordia.submitImplementationReview(ctx.sessionId));
    return;
  }

  // Direct local PR submission — repo_path + branch だけで Revisor へ出す
  // (Cc POST /v1/prs/local/direct の proxy)。 implement review と違い session の
  // repo binding を要求しない。 session id は審査結果 inject の戻り先として付ける。
  if (method === "POST" && url === "/v1/pr/submit") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { repo_path?: unknown; branch?: unknown } | null;
    const repoPath = typeof payload?.repo_path === "string" ? payload.repo_path.trim() : "";
    if (!repoPath) return writeJson(res, 400, { error: "repo_path (string) required" });
    if (payload?.branch !== undefined &&
        (typeof payload.branch !== "string" || payload.branch.trim().length === 0)) {
      return writeJson(res, 400, { error: "branch must be a non-empty string when provided" });
    }
    try {
      writeJson(res, 200, await ctx.concordia.submitDirectLocalPr(ctx.sessionId, {
        repo_path: repoPath,
        ...(typeof payload?.branch === "string" ? { branch: payload.branch.trim() } : {}),
      }));
    } catch (error) {
      if (!(error instanceof PrSubmissionUnknownError)) throw error;
      writeJson(res, 502, { error: error.message });
    }
    return;
  }

  // Session-authenticated Concordia proxies (Stage 6): stamp this session's id
  // authoritatively and attach in-memory x-concordia-session-id +
  // x-concordia-session-secret without exposing the secret to wrapped children.
  if (
    method === "POST"
    && (url === "/v1/delegation/invoke" || url === "/v1/cloud-work/runs" || url === "/v1/taskflow/tasks")
  ) {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const raw = body.value;
    if (!raw || typeof raw !== "object" || Array.isArray(raw)) {
      return writeJson(res, 400, { error: "JSON object body required" });
    }
    const payload = raw as Record<string, unknown>;
    try {
      const reply = url === "/v1/delegation/invoke"
        ? await ctx.concordia.proxyDelegationInvoke(ctx.sessionId, payload)
        : url === "/v1/cloud-work/runs"
          ? await ctx.concordia.proxyCloudWorkRun(ctx.sessionId, payload)
          : await ctx.concordia.proxyTaskflowTask(ctx.sessionId, payload);
      return writeJson(res, reply.status, reply.body);
    } catch {
      return writeJson(res, 502, { error: "concordia_proxy_failed" });
    }
  }

  // Pull the wrapped agent's recent transcript. transcript-tail normally only
  // *pushes* frames to Concordia; this lets a local caller (e.g. a delegation
  // monitor) ask "what is this session doing right now?" without parsing the
  // TUI or hunting for the provider's JSONL on disk.
  //   ?limit=N   how many trailing lines to read (1..500, default 50)
  //   ?raw=1     return parsed raw JSONL objects instead of slim frames
  if (method === "GET" && url.startsWith("/v1/transcript")) {
    if (!ctx.getTranscript) {
      return writeJson(res, 503, {
        error: "transcript tail not available (no Concordia / no pty for this session)",
      });
    }
    const u = new URL(url, "http://localhost");
    const limitRaw = Number(u.searchParams.get("limit") ?? "50");
    const limit = Number.isFinite(limitRaw)
      ? Math.max(1, Math.min(500, Math.floor(limitRaw)))
      : 50;
    const rawParam = u.searchParams.get("raw");
    const raw = rawParam === "1" || rawParam === "true";
    writeJson(res, 200, ctx.getTranscript(limit, raw));
    return;
  }

  // POST /v1/repin — /clear なしで relay を生 transcript へ束縛し直す (stall 手動復帰)。
  // Concordia の re-pin Reaction-Workflow / 運用者が叩く。 transcript-tail 未起動なら 503。
  // worktree の作成・片付け・ブランチ削除を Structor に任せる (spec/feature/structor-worktree.md)。
  // 前提条件の確認と監査は Structor が行う。 断られた操作を別の手段でやり直さない。
  // Concordia を介さないので、 Concordia が無くても使える。
  if (method === "POST" && url === "/v1/worktree") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const parsed = parseWorktreeRequest(body.value);
    if (!parsed.ok) return writeJson(res, 400, { error: parsed.error });
    const outcome = await runStructor(structorArgs(parsed.value), { env: process.env });
    return writeJson(res, httpStatusFor(outcome), { op: parsed.value.op, ...outcome });
  }

  if (method === "POST" && url === "/v1/repin") {
    if (!ctx.repinTranscript) {
      return writeJson(res, 503, {
        error: "transcript tail not available (no Concordia / no pty for this session)",
      });
    }
    const r = ctx.repinTranscript();
    writeJson(res, r.ok ? 200 : 409, { ok: r.ok, path: r.path });
    return;
  }

  // Filesystem RPC — cwd-confined. Concordia proxies through these.
  if (method === "GET" && url.startsWith("/v1/fs/read")) {
    const u = new URL(url, "http://localhost");
    const p = u.searchParams.get("path") ?? "";
    const out = fsRead(ctx.meta.cwd, p);
    if ("error" in out) return writeJson(res, 400, out);
    return writeJson(res, 200, out);
  }

  if (method === "GET" && url.startsWith("/v1/fs/list")) {
    const u = new URL(url, "http://localhost");
    const p = u.searchParams.get("path") ?? ".";
    const out = fsList(ctx.meta.cwd, p);
    if ("error" in out) return writeJson(res, 400, out);
    return writeJson(res, 200, out);
  }

  if (method === "GET" && url.startsWith("/v1/fs/grep")) {
    const u = new URL(url, "http://localhost");
    const pattern = u.searchParams.get("pattern") ?? "";
    const path = u.searchParams.get("path") ?? undefined;
    const flags = u.searchParams.get("flags") ?? undefined;
    const out = fsGrep(ctx.meta.cwd, pattern, { path, flags });
    if ("error" in out) return writeJson(res, 400, out);
    return writeJson(res, 200, out);
  }

  if (method === "GET" && url.startsWith("/v1/conflicts")) {
    if (!ctx.concordia) {
      return writeJson(res, 503, { error: "Concordia not registered for this session" });
    }
    const u = new URL(url, "http://localhost");
    const repo = u.searchParams.get("repo") ?? ctx.meta.cwd;
    const branch = u.searchParams.get("branch") ?? undefined;
    const reply = await ctx.concordia.conflicts({
      repo,
      branch,
      excludeSession: ctx.sessionId ?? undefined,
    });
    writeJson(res, 200, reply);
    return;
  }

  // /v1/internal/* — called by `lictor cli permission-hook` (the PreToolUse
  // hook script) and by Concordia's permission-response proxy. Not for hooks
  // running inside claude (those should use /v1/title, /v1/chat, etc.).
  if (method === "POST" && url === "/v1/internal/permission-check") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as {
      tool_name?: unknown;
      tool_input?: unknown;
      permission_mode?: unknown;
      tool_use_id?: unknown;
      guard_result?: unknown;
    };
    if (typeof payload.tool_name !== "string") {
      return writeJson(res, 400, { error: "tool_name (string) required" });
    }
    // 観測・監査は permission-runtime が持つ。 ここは HTTP の入口だけ。
    //
    // hook は **絶対に掴まない**。 PreToolUse は Claude が許可判定を行う前に走るので、
    // ここで待つと settings.json で自動許可されるはずのものまでカードになる
    // (2026-08-14 に非 auto セッションで実害)。 実際に人間へ聞かれたかどうかは
    // Notification hook だけが知っている。
    permissions.observeCheck({ ...payload, tool_name: payload.tool_name });
    return writeJson(res, 200, {
      deferred: true,
      reason: "recorded; the Notification hook reports if a human is actually asked",
    });
  }

  // PreToolUse(AskUserQuestion) hook (`lictor cli ask-question-hook`) が picker-open
  // 時に叩く。 質問を **回答前に** Concordia へ早期投稿し、 Discord から答えられる
  // ようにする。 transcript-tail の遅延投稿は Concordia 側の冪等化で重複しない。
  if (method === "POST" && url === "/v1/internal/ask-question") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 200, { ok: true, skipped: "no concordia" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { questions?: unknown };
    const pqs = extractPendingQuestions(payload.questions);
    const baseUrl = ctx.concordia.cfg.baseUrl;
    const sid = ctx.sessionId;
    const authHeaders = ctx.concordia.sessionAuthHeaders?.(sid);
    // deny を返さない起動 (= picker を開かせる) では投稿完了を待つ必要がない。
    // picker をネットワーク往復で待たせないよう fire-and-forget のままにする。
    if (ctx.askUserQuestionDisabled !== true) {
      for (const pq of pqs) {
        void postPendingQuestion(baseUrl, sid, pq, authHeaders);
      }
      return writeJson(res, 200, { ok: true, count: pqs.length, ask_user_question_disabled: false });
    }
    // deny する起動では **投稿の成否を待ってから** フラグを返す。 deny の文面は
    // 「質問は送信済みだからターンを閉じて待て」 と言い切るので、 Concordia への
    // 投稿が落ちたまま deny すると質問がどこにも出ないままセッションが黙って
    // 止まる (この PR が潰そうとしている事故そのもの)。 1 件も登録できなければ
    // fail-open して picker を開かせる。
    const posted = await Promise.all(pqs.map((pq) => postPendingQuestion(baseUrl, sid, pq, authHeaders)));
    const registered = posted.filter((qid) => qid != null).length;
    if (registered === 0 && pqs.length > 0) {
      process.stderr.write(
        "lictor: ask-question early-post failed; letting the picker open (fail-open)\n",
      );
    }
    // hook はこのフラグを見て picker を deny する。 質問が実際に Concordia へ
    // 届いたときだけ true にする。
    return writeJson(res, 200, {
      ok: true,
      count: pqs.length,
      registered,
      ask_user_question_disabled: registered > 0,
    });
  }

  // Notification hook (`lictor cli notification-hook`) の入口。 Claude が人間の
  // 入力待ちで止まったときだけ来るので、 「settings に関わらず本当に許可が要るもの」
  // の唯一の確かな合図になる。 セッションは既に止まっているので、 ここでの往復は
  // 追加のレイテンシにならない。
  if (method === "POST" && url === "/v1/internal/notification") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { message?: unknown };
    const outcome = await permissions.handleNotification(payload.message);
    return writeJson(res, 200, {
      ok: true,
      kind: outcome.kind,
      matched: outcome.matched,
      posted: outcome.posted,
      request_id: outcome.requestId,
    });
  }

  // SendUserFile の PostToolUse hook (`lictor cli send-file-hook`) の入口。
  // SendUserFile 自体はローカル harness にファイルを渡すだけで Discord には
  // 届かないため、 ここで Concordia chat の添付へ載せ替える。 channel を
  // "system" にするのは、 egress が chitchat / consultation / 報告 を meta
  // チャンネルへ強制送出する (forceMeta) のを避け、 セッション自身のチャンネルへ
  // 出すため。 送信先 channel ID は sidecar が authoritative に刻印する。
  if (method === "POST" && url === "/v1/internal/send-file") {
    if (!ctx.concordia || !ctx.sessionId) {
      return writeJson(res, 200, { ok: true, skipped: "no concordia" });
    }
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const relay = extractSendFileRelay({ tool_name: "SendUserFile", tool_input: body.value });
    if (!relay) return writeJson(res, 400, { error: "files (non-empty string[]) required" });
    const base = {
      channel: "system",
      author_label: defaultAuthorLabel(ctx),
      session_id: ctx.sessionId,
      discord_channel_id: resolveDiscordChannelId(ctx, "session"),
    } as const;
    try {
      const reply = await ctx.concordia.chat({
        ...base,
        text: buildSendFileText(relay),
        attachment_paths: relay.files,
      });
      return writeJson(res, 200, { ok: true, relayed: relay.files.length, message: reply });
    } catch (error) {
      // 添付が拒否されても無言で消さず、ローカル構成や外部応答を伏せた理由と
      // ファイル名だけは Discord に残す。二度目も失敗したら送る手段がない。
      const reason = describeSendFileRelayFailure(error);
      try {
        await ctx.concordia.chat({ ...base, text: buildSendFileFallbackText(relay, reason) });
      } catch {
        // fallback も落ちたら送る手段が無い。 呼び出し元 (hook) は exit 0 のままで良い。
      }
      return writeJson(res, 502, { ok: false, error: reason });
    }
  }

  if (method === "POST" && url === "/v1/internal/permission-response") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    const payload = body.value as { request_id?: unknown; decision?: unknown; reason?: unknown };
    if (typeof payload.request_id !== "string") {
      return writeJson(res, 400, { error: "request_id (string) required" });
    }
    if (payload.decision !== "allow" && payload.decision !== "deny" && payload.decision !== "ask") {
      return writeJson(res, 400, { error: "decision must be 'allow', 'deny', or 'ask'" });
    }
    // 許可カードは常に Notification 起点で、 hook は掴んでいない。 開いている TUI
    // ダイアログへ打鍵で回答する (第 2 trust boundary — 固定シーケンスのみ)。
    const answered = permissions.answer(payload.request_id, payload.decision);
    if (!answered.handled) {
      return writeJson(res, 404, { error: "no pending request with that id (timed out or unknown)" });
    }
    if (answered.error) return writeJson(res, 503, { error: answered.error });
    return writeJson(res, 200, { ok: true, via: "keystroke" });
  }

  // Concordia の session DELETE 後に呼ばれ、ラップ中の AI プロセスを終了させる。
  // 既定は「猶予付き終了」: session-end の session-log 保存を途中で殺さないよう、
  // transcript が一定時間 (既定 5 分) 無活動になってから kill する。
  // body `{ "immediate": true }` で従来の即時 kill (外部からの強制停止用)。
  // Lictor の cleanup() が onExit で走るので Concordia への unregister も後続する。
  if (method === "POST" && url === "/v1/internal/force-exit") {
    const body = await readJson(req);
    const immediate = body.ok && (body.value as { immediate?: unknown })?.immediate === true;
    if (ctx.requestGracefulExit) {
      ctx.requestGracefulExit({ immediate });
      return writeJson(res, 200, { ok: true, mode: immediate ? "immediate" : "graceful" });
    }
    // 後方互換: graceful 未配線でも即時 kill は使えるように。
    if (!ctx.forceExit) {
      return writeJson(res, 503, { error: "force-exit not available (no pty)" });
    }
    ctx.forceExit();
    writeJson(res, 200, { ok: true, mode: "immediate" });
    return;
  }

  if (method === "POST" && url === "/v1/shutdown") {
    const body = await readJson(req);
    if (!body.ok) return writeJson(res, 400, { error: body.error });
    if (!ctx.shutdown) return writeJson(res, 503, { error: "shutdown not available" });
    const request = parseShutdownRequest(body.value);
    if (!request) return writeJson(res, 400, { error: "invalid shutdown request" });
    await ctx.shutdown.run(request, (result) => writeJsonAndWait(res, 200, result));
    return;
  }

  writeJson(res, 404, { error: "not found" });
}

function writeJsonAndWait(
  res: http.ServerResponse,
  status: number,
  body: unknown,
): Promise<void> {
  return new Promise((resolve) => {
    let settled = false;
    const settle = () => {
      if (settled) return;
      settled = true;
      resolve();
    };
    res.once("finish", settle);
    res.once("close", settle);
    writeJson(res, status, body);
  });
}

function randomUuid(): string {
  // Avoid a top-level import just for this — keep sidecar.ts minimal-dep.
  // Node's randomUUID is on `node:crypto`.
  // eslint-disable-next-line @typescript-eslint/no-require-imports
  return (globalThis.crypto?.randomUUID?.() as string | undefined) ?? Math.random().toString(36).slice(2);
}

/**
 * Default `author_label` follows the LUDIARS convention of
 * `<role> / <name>` (e.g. `深掘り型 / 淵渡 一`). Falls back to role-only
 * or persona-name-only when half the data is missing, then to a literal
 * `lictor` so the chat call never fails purely for label reasons.
 */
/**
 * チャンネル名 → Lictor が握る Discord channel ID。Concordia egress に明示
 * 送信先を渡し、 session→channel の DB ルックアップ依存 (混線の温床) を外す
 * (spec/discord-lictor-relay.md §4.2)。未取得 / 該当なしは undefined を返し、
 * Concordia 側の従来 routing に委ねる (後方互換)。
 */
export function resolveDiscordChannelId(ctx: SidecarContext, channel: string): string | undefined {
  const d = ctx.meta.discord;
  if (!d) return undefined;
  switch (channel) {
    case "chitchat":
      return d.meta_channels.chitchat ?? undefined;
    case "consultation":
      return d.meta_channels.consultation ?? undefined;
    case "報告":
    case "houkoku":
      return d.meta_channels.houkoku ?? undefined;
    case "system":
      return d.meta_channels.system ?? undefined;
    case "session":
      return d.session_channel_id ?? undefined;
    default:
      return undefined;
  }
}

function defaultAuthorLabel(ctx: SidecarContext): string {
  const persona = ctx.meta.persona;
  const role = (persona?.name as string | undefined) ?? ctx.roleLabel ?? null;
  const displayName = (persona?.display_name as string | undefined) ?? null;
  if (role && displayName) return `${role} / ${displayName}`;
  if (role) return role;
  if (displayName) return displayName;
  return "lictor";
}

/**
 * Strip controls / quotes / leading slashes that would break claude's
 * /rename parser or let a malicious caller chain commands.
 * - C0 + DEL: would terminate the line early or inject other key events.
 * - Leading "/": prevents the caller from sneaking in another slash command.
 * - 200-char cap matches sanitizeTitle's contract — Web UI truncates anyway.
 */
export function sanitizeRenameArg(text: string): string {
  return text
    .replace(/[\x00-\x1f\x7f]/g, "")
    .replace(/^\/+/, "")
    .trim()
    .slice(0, 200);
}

/**
 * Validate a slash-command name. Claude Code recognizes `/clear`,
 * `/compact`, `/help`, `/cost`, `/model`, `/export`, `/rename`, `/init`,
 * `/resume`, etc. All are lowercase ASCII + dash, ≤ 40 chars. Anything
 * else is almost certainly an injection attempt or typo — return null
 * and let the caller 400.
 */
export function sanitizeSlashCmd(cmd: string): string | null {
  const trimmed = cmd.trim().replace(/^\/+/, "").toLowerCase();
  if (!/^[a-z][a-z0-9-]{0,40}$/.test(trimmed)) return null;
  return trimmed;
}

/**
 * Strip dangerous control bytes from a raw keystroke payload, allowing
 * the few that TUIs legitimately need (Enter, Tab, Backspace, DEL, ESC).
 * `\x03` (Ctrl-C / SIGINT) is intentionally dropped — a caller that
 * wanted to interrupt the wrapped claude would use OS signals, not
 * loopback HTTP, and we don't want a stray hook to terminate the user's
 * session by accident.
 */
export function sanitizeKeySeq(data: string): string {
  // Allow: \b (0x08), \t (0x09), \n (0x0a), \r (0x0d), ESC (0x1b),
  //         all printable ≥ 0x20 (incl. DEL 0x7f), all multibyte.
  // Reject: 0x00-0x07, 0x0b, 0x0c, 0x0e-0x1a, 0x1c-0x1f.
  return data.replace(/[\x00-\x07\x0b\x0c\x0e-\x1a\x1c-\x1f]/g, "");
}

/**
 * Build the keystroke sequence needed to pick the Nth option in
 * Claude Code's AskUserQuestion picker (1-indexed).
 *
 *   answer=1                       → just Enter (default is first option)
 *   answer=N (N > 1)               → (N-1) Down-Arrow then Enter
 *
 * `escape_first` prepends ESC, useful when an editor / autocomplete is
 * already open and the picker is one level up the focus stack.
 */
export function buildAnswerSequence(choice: number, escapeFirst = false): string {
  if (!Number.isInteger(choice) || choice < 1 || choice > 50) {
    throw new Error("choice must be an integer in [1, 50]");
  }
  const DOWN = "\x1b[B";
  let seq = "";
  if (escapeFirst) seq += "\x1b";
  seq += DOWN.repeat(choice - 1);
  seq += "\r";
  return seq;
}

/** 許可の画面が開いている。 コマンドの Enter が答えになるので打たない。 済んでから送り直してよい。 */
const PERMISSION_PENDING = "permission_pending";

function writeJson(res: http.ServerResponse, status: number, body: unknown): void {
  res.writeHead(status, { "content-type": "application/json" });
  res.end(JSON.stringify(body));
}

/**
 * 許可経路の実体を組み立てる。 Concordia handle は sidecar 起動後に差さるため、
 * runtime からは呼び出し時に ctx を読む (defer observer と同じ理由)。
 */
function createPermissionRuntime(ctx: SidecarContext): PermissionRuntime {
  return new PermissionRuntime(
    {
      get sessionId() {
        return ctx.sessionId;
      },
      get cwd() {
        return ctx.meta.cwd;
      },
      get concordia() {
        return ctx.concordia;
      },
      get ptyWriter() {
        return ctx.ptyWriter;
      },
      get hold() {
        return ctx.permissionHold ?? null;
      },
    },
    {
      pending: ctx.permissionPending,
      audit: ctx.permissionAudit,
      notifications: ctx.notificationPermissions,
    },
  );
}

interface JsonResult {
  ok: boolean;
  value?: unknown;
  error?: string;
}

function readJson(req: http.IncomingMessage): Promise<JsonResult> {
  return new Promise((resolve) => {
    const chunks: Buffer[] = [];
    let total = 0;
    const MAX = 64 * 1024;
    req.on("data", (c: Buffer) => {
      total += c.length;
      if (total > MAX) {
        req.destroy();
        resolve({ ok: false, error: "body too large" });
        return;
      }
      chunks.push(c);
    });
    req.on("end", () => {
      const raw = Buffer.concat(chunks).toString("utf8");
      if (!raw) {
        resolve({ ok: true, value: {} });
        return;
      }
      try {
        resolve({ ok: true, value: JSON.parse(raw) });
      } catch {
        resolve({ ok: false, error: "invalid JSON" });
      }
    });
    req.on("error", (e) => resolve({ ok: false, error: e.message }));
  });
}
