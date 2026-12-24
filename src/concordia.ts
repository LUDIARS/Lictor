import type {
  ConcordiaChatPayload,
  ConcordiaConflictsResponse,
  ConcordiaEventPayload,
  ConcordiaInquiryPayload,
  ConcordiaPersona,
  ConcordiaProxyResponse,
  ConcordiaRegisterOptions,
  ConcordiaSessionRegister,
  ConcordiaSessionResponse,
  DeleteSessionResponse,
  DiscordChannels,
  PendingTasksResponse,
  SessionPatch,
} from "./concordia-types.js";

import { isMissingReportResponse, ReportNotFoundError } from "./report-append-error.js";
import { requestImplementationBind } from "./implementation-bind.js";
import { requestDirectLocalPr } from "./pr-submit-proxy.js";
import {
  buildRegisterHeaders,
  buildSessionAuthHeaders,
  normalizeSessionSecret,
  redactSecrets,
} from "./session-secret.js";

const DEFAULT_HOST = "127.0.0.1";
const SESSION_END_DONE_TIMEOUT_MS = 5_000;
// unregister は wrapper の終了経路 (wrap.ts の cleanup) から呼ばれる。 Concordia が
// 詰まっているとき無期限に待つと cleanup が解決せず process.exit へ到達できないため、
// wrapper が OS プロセスとして永久に残る。 上限を切って best-effort に倒す。
const UNREGISTER_TIMEOUT_MS = 5_000;
// Concordia backend の loopback port。 Concordia 本体 (concordia.config.json /
// shared/config.ts) は 11111 を bind するため既定もそれに揃える。 通常は Concordia が
// spawn 時に CONCORDIA_HOST/PORT を注入するので、 この既定は env 無し起動時のみ効く。
// (canonical infra/PORT-MAP.md は 17330 を記載しているが、 実体は 11111。 PORT-MAP 側の
// 全面見直し時に再整理予定。)
const DEFAULT_PORT = 11111;

export interface ConcordiaConfig {
  host: string;
  port: number;
  baseUrl: string;
  enabled: boolean;
}

export function loadConcordiaConfig(env: NodeJS.ProcessEnv = process.env): ConcordiaConfig {
  const host = env.CONCORDIA_HOST?.trim() || DEFAULT_HOST;
  const port = Number(env.CONCORDIA_PORT) || DEFAULT_PORT;
  const enabled = env.LICTOR_DISABLE_CONCORDIA !== "1";
  return {
    host,
    port,
    baseUrl: `http://${host}:${port}`,
    enabled,
  };
}

export interface RegisteredSession {
  id: string;
  persona: ConcordiaPersona | null;
  roleLabel: string | null;
}

export class ConcordiaClient {
  #sessionId: string | null = null;
  #sessionSecret: string | null = null;

  constructor(public readonly cfg: ConcordiaConfig) {}

  /** True when this client currently holds an in-memory Concordia session secret. */
  hasSessionSecret(): boolean {
    return this.#sessionSecret !== null;
  }

  /**
   * Return `x-concordia-session-id` + `x-concordia-session-secret` headers for
   * this client's registered session. Returns `{}` when no secret was issued
   * (older Concordia) or when `sessionId` does not match the registered id.
   */
  sessionAuthHeaders(sessionId?: string): Record<string, string> {
    if (sessionId !== undefined && this.#sessionId !== null && sessionId !== this.#sessionId) {
      return {};
    }
    return buildSessionAuthHeaders(this.#sessionId, this.#sessionSecret);
  }

  async register(
    payload: ConcordiaSessionRegister,
    options?: ConcordiaRegisterOptions,
  ): Promise<RegisteredSession> {
    const headers = buildRegisterHeaders(payload.metadata, options?.ownerStamp);
    const res = await this.requestJson<ConcordiaSessionResponse>(
      "POST",
      "/v1/sessions",
      payload,
      {
        headers,
        includeSessionAuth: false,
        redact: [options?.ownerStamp],
      },
    );
    this.#sessionId = payload.id;
    this.#sessionSecret = normalizeSessionSecret(res.session_secret);
    const persona = res.persona ?? null;
    const roleLabel =
      (res.session?.metadata?.role_label as string | undefined) ??
      (persona?.role_label as string | undefined) ??
      null;
    return { id: payload.id, persona, roleLabel };
  }

  async unregister(id: string): Promise<DeleteSessionResponse | null> {
    // Best-effort — server may already have GC'd if WS connection dropped.
    try {
      return await this.fetchJson<DeleteSessionResponse>(
        "DELETE",
        `/v1/sessions/${encodeURIComponent(id)}`,
        undefined,
        AbortSignal.timeout(UNREGISTER_TIMEOUT_MS),
      );
    } catch {
      return null;
    }
  }

  /**
   * session-end の終局処理が完了したことを Concordia へ通知する。
   *
   * Concordia はこの通知を受けて `session_end_pending_at` を解除し、記録済み PID の
   * 停止を確定させる。通知が来ないと Concordia 側は時間ベースの保険回収 (5分) に
   * 落ちるだけなので、失敗しても shutdown は継続してよい — ただし握り潰さず
   * 呼び出し側へ投げ、warning として観測できるようにする。
   */
  async reportSessionEndDone(id: string): Promise<void> {
    await this.fetchJson(
      "POST",
      `/v1/sessions/${encodeURIComponent(id)}/session-end-done`,
      {},
      AbortSignal.timeout(SESSION_END_DONE_TIMEOUT_MS),
    );
  }

  async patchSession(id: string, patch: SessionPatch): Promise<void> {
    await this.fetchJson("PATCH", `/v1/sessions/${encodeURIComponent(id)}`, patch);
  }

  /**
   * TB-MULTI: checkout の登録を足す (`lictor cli task set --repo`)。先頭の登録 (repo_path / branch) は変えない。
   * Cc が保存して読み直した登録を返す。
   */
  async addWorkingTarget(id: string, target: { repo: string; branch: string }): Promise<unknown> {
    return this.fetchJson("PATCH", `/v1/sessions/${encodeURIComponent(id)}/working-targets`, { add: target });
  }

  async pendingTasks(id: string): Promise<PendingTasksResponse> {
    return this.fetchJson<PendingTasksResponse>(
      "GET",
      `/v1/sessions/${encodeURIComponent(id)}/pending-tasks`,
    );
  }

  async stat(id: string, payload: unknown): Promise<void> {
    await this.fetchJson("POST", `/v1/stat/${encodeURIComponent(id)}`, { payload });
  }

  async chat(payload: ConcordiaChatPayload): Promise<unknown> {
    return this.fetchJson("POST", "/v1/chat", payload);
  }

  /**
   * 自分の session に紐づく Discord channel ID 群を取得する
   * (spec/discord-lictor-relay.md §4.1)。channel 作成は非同期なので
   * session_channel_id は初回 null になりうる — 呼び出し側がリトライする。
   */
  async discordChannels(id: string): Promise<DiscordChannels> {
    return this.fetchJson<DiscordChannels>(
      "GET",
      `/v1/sessions/${encodeURIComponent(id)}/discord-channels`,
    );
  }

  /**
   * daily-report の感想文 (monologue) を session の report に追記する。
   * session_id は呼び出し側 (sidecar) が authoritative に渡す。
   */
  async reportAppend(id: string, payload: { role: string; monologue: string }): Promise<unknown> {
    return this.fetchJson(
      "POST",
      `/v1/reports/${encodeURIComponent(id)}/append`,
      payload,
      undefined,
      true,
    );
  }

  async event(id: string, payload: ConcordiaEventPayload): Promise<unknown> {
    return this.fetchJson(
      "POST",
      `/v1/sessions/${encodeURIComponent(id)}/event`,
      payload,
    );
  }

  async inquiry(payload: ConcordiaInquiryPayload): Promise<unknown> {
    return this.fetchJson("POST", "/v1/inquiry", payload);
  }

  async bindImplementation(
    id: string,
    payload: { cwd: string; task: string },
  ): Promise<unknown> {
    return requestImplementationBind(this.cfg.baseUrl, id, payload, this.sessionAuthHeaders(id));
  }

  async controlImplementationService(
    id: string,
    payload: { service_code: string; action: "start" | "stop" | "restart"; note?: string },
  ): Promise<unknown> {
    return this.fetchJson("POST", "/v1/implementation-tools/service", {
      session_id: id,
      ...payload,
    });
  }

  async submitImplementationReview(id: string): Promise<unknown> {
    return this.fetchJson("POST", "/v1/implementation-tools/review", { session_id: id });
  }

  /**
   * Direct local PR submission (repo_path + branch, session binding optional).
   * The session id is attached so the review's terminal result is injected
   * back here, but Concordia does not require this session to be bound to the
   * repository — that is the point of the direct path.
   */
  async submitDirectLocalPr(
    id: string,
    payload: { repo_path: string; branch?: string },
  ): Promise<unknown> {
    return requestDirectLocalPr(this.cfg.baseUrl, id, payload, this.sessionAuthHeaders(id));
  }

  async invokeDelegation(id: string, payload: Record<string, unknown>): Promise<unknown> {
    return this.fetchJson("POST", "/v1/delegation/invoke", {
      ...payload,
      parent_session_id: id,
    });
  }

  async submitCloudWorkRun(id: string, payload: Record<string, unknown>): Promise<unknown> {
    return this.fetchJson("POST", "/v1/cloud-work/runs", {
      ...payload,
      session_id: id,
    });
  }

  async createTaskflowTask(id: string, payload: Record<string, unknown>): Promise<unknown> {
    return this.fetchJson("POST", "/v1/taskflow/tasks", {
      ...payload,
      session_id: id,
    });
  }

  async proxyDelegationInvoke(
    id: string,
    payload: Record<string, unknown>,
  ): Promise<ConcordiaProxyResponse> {
    return this.proxySessionPost(id, "/v1/delegation/invoke", payload, "parent_session_id");
  }

  async proxyCloudWorkRun(
    id: string,
    payload: Record<string, unknown>,
  ): Promise<ConcordiaProxyResponse> {
    return this.proxySessionPost(id, "/v1/cloud-work/runs", payload, "session_id");
  }

  async proxyTaskflowTask(
    id: string,
    payload: Record<string, unknown>,
  ): Promise<ConcordiaProxyResponse> {
    return this.proxySessionPost(id, "/v1/taskflow/tasks", payload, "session_id");
  }

  /**
   * Notify Concordia that a PreToolUse hook is blocked waiting for a
   * decision. Concordia broadcasts a session-targeted
   * `session.permission_request` event so the Web UI modal shows up.
   * Response arrives separately via `/v1/internal/permission-response`
   * (proxied from Concordia's `/v1/sessions/:id/permission-response`).
   */
  async permissionRequest(
    id: string,
    payload: { request_id: string; tool_name: string; tool_input: unknown },
  ): Promise<unknown> {
    return this.fetchJson(
      "POST",
      `/v1/sessions/${encodeURIComponent(id)}/permission-request`,
      payload,
    );
  }

  async conflicts(opts: {
    repo: string;
    branch?: string;
    excludeSession?: string;
  }): Promise<ConcordiaConflictsResponse> {
    const params = new URLSearchParams();
    params.set("repo", opts.repo);
    if (opts.branch) params.set("branch", opts.branch);
    if (opts.excludeSession) params.set("exclude_session", opts.excludeSession);
    return this.fetchJson<ConcordiaConflictsResponse>(
      "GET",
      `/v1/monitor/conflicts?${params.toString()}`,
    );
  }

  /**
   * Open a WebSocket to /ws?session=<id>&enrollment=<spawn-id> for liveness.
   * `enrollment` must be the same spawn identity registered in the session
   * metadata. Non-Concordia launches pass null because they have no enrollment.
   * Concordia treats an
   * active WS as a heartbeat substitute (no need to POST /v1/sessions/:id/heartbeat).
   *
   * If `onMessage` is supplied, broadcast JSON events from Concordia's
   * eventBus are decoded and dispatched. Otherwise messages are ignored
   * (pre-v0.3 behavior).
   *
   * Returns an object with close() and an isOpen indicator. Reconnects on
   * unexpected close with exponential backoff capped at 30s.
   */
  openLiveness(
    id: string,
    enrollment: string | null,
    onMessage?: WsMessageHandler,
    onDisconnect?: () => void,
  ): LivenessHandle {
    return new LivenessHandle(this.cfg, id, enrollment, onMessage, onDisconnect);
  }

  private async proxySessionPost(
    sessionId: string,
    path: string,
    payload: Record<string, unknown>,
    idField: "session_id" | "parent_session_id",
  ): Promise<ConcordiaProxyResponse> {
    const url = `${this.cfg.baseUrl}${path}`;
    const headers: Record<string, string> = {
      "content-type": "application/json",
      ...this.sessionAuthHeaders(sessionId),
    };
    let res: Response;
    try {
      res = await fetch(url, {
        method: "POST",
        headers,
        body: JSON.stringify({ ...payload, [idField]: sessionId }),
      });
    } catch (err) {
      const msg = redactSecrets(err instanceof Error ? err.message : String(err), [this.#sessionSecret]);
      throw new Error(`Concordia POST ${path}: ${msg}`);
    }
    const rawText = redactSecrets(await res.text(), [this.#sessionSecret]);
    if (!rawText) return { status: res.status, body: {} };
    try {
      return { status: res.status, body: JSON.parse(rawText) as unknown };
    } catch {
      return { status: res.status, body: { error: rawText.slice(0, 200) } };
    }
  }

  private async fetchJson<T>(
    method: string,
    path: string,
    body?: unknown,
    signal?: AbortSignal,
    diagnoseMissingReport = false,
  ): Promise<T> {
    return this.requestJson<T>(method, path, body, {
      signal,
      diagnoseMissingReport,
      includeSessionAuth: true,
    });
  }

  private async requestJson<T>(
    method: string,
    path: string,
    body: unknown,
    opts: {
      headers?: Record<string, string>;
      signal?: AbortSignal;
      diagnoseMissingReport?: boolean;
      includeSessionAuth?: boolean;
      redact?: ReadonlyArray<string | null | undefined>;
    } = {},
  ): Promise<T> {
    const url = `${this.cfg.baseUrl}${path}`;
    const mergedHeaders: Record<string, string> = {
      ...(body !== undefined ? { "content-type": "application/json" } : {}),
      ...(opts.includeSessionAuth !== false ? this.sessionAuthHeaders() : {}),
      ...opts.headers,
    };
    const init: RequestInit = {
      method,
      headers: Object.keys(mergedHeaders).length > 0 ? mergedHeaders : undefined,
      body: body !== undefined ? JSON.stringify(body) : undefined,
      signal: opts.signal,
    };
    const secretsToRedact = [this.#sessionSecret, ...(opts.redact ?? [])];
    let res: Response;
    try {
      res = await fetch(url, init);
    } catch (err) {
      const raw = err instanceof Error ? err.message : String(err);
      const safe = redactSecrets(raw, secretsToRedact);
      if (safe !== raw) throw new Error(safe);
      throw err;
    }
    const text = await res.text();
    if (!res.ok) {
      if (opts.diagnoseMissingReport && isMissingReportResponse(res.status, text)) {
        throw new ReportNotFoundError();
      }
      // 切ってから伏せると、 境目で割れた秘密の前半が残る。
      const safePreview = redactSecrets(text, secretsToRedact).slice(0, 200);
      throw new Error(`Concordia ${method} ${path}: HTTP ${res.status} ${safePreview}`);
    }
    if (!text) return {} as T;
    try {
      return JSON.parse(text) as T;
    } catch {
      throw new Error(`Concordia ${method} ${path}: non-JSON response`);
    }
  }
}

export type WsMessageHandler = (msg: unknown) => void;

export function buildLivenessUrl(
  cfg: Pick<ConcordiaConfig, "host" | "port">,
  sessionId: string,
  enrollment: string | null,
): string {
  const params = new URLSearchParams({ session: sessionId });
  if (enrollment) params.set("enrollment", enrollment);
  return `ws://${cfg.host}:${cfg.port}/ws?${params.toString()}`;
}

export function isTerminalLivenessClose(code: number): boolean {
  // Concordia uses WebSocket policy violation for a missing or invalid
  // enrollment. The credential is immutable for this wrapper, so reconnecting
  // can only repeat the same authentication failure.
  return code === 1008;
}

export class LivenessHandle {
  private ws: WebSocket | null = null;
  private closed = false;
  private retryMs = 1000;
  private timer: NodeJS.Timeout | null = null;
  private readonly openWaiters = new Set<(opened: boolean) => void>();

  constructor(
    private readonly cfg: ConcordiaConfig,
    private readonly sessionId: string,
    private readonly enrollment: string | null,
    private readonly onMessage?: WsMessageHandler,
    private readonly onDisconnect?: () => void,
  ) {
    this.connect();
  }

  isOpen(): boolean {
    return this.ws !== null && this.ws.readyState === WebSocket.OPEN;
  }

  /**
   * Resolve `true` once the socket is open. Resolves `false` when the current
   * attempt closes, when the handle is closed, or after `timeoutMs`; the
   * reconnect loop keeps running either way.
   */
  whenOpen(timeoutMs: number): Promise<boolean> {
    if (this.isOpen()) return Promise.resolve(true);
    if (this.closed) return Promise.resolve(false);
    return new Promise((resolve) => {
      const done = (opened: boolean): void => {
        clearTimeout(timer);
        this.openWaiters.delete(done);
        resolve(opened);
      };
      const timer = setTimeout(done, timeoutMs, false);
      this.openWaiters.add(done);
    });
  }

  private settleOpenWaiters(opened: boolean): void {
    for (const waiter of [...this.openWaiters]) waiter(opened);
  }

  close(): void {
    this.closed = true;
    this.settleOpenWaiters(false);
    if (this.timer) {
      clearTimeout(this.timer);
      this.timer = null;
    }
    if (this.ws) {
      try {
        this.ws.close();
      } catch {
        // ignore
      }
      this.ws = null;
    }
  }

  private connect(): void {
    if (this.closed) return;
    const wsUrl = buildLivenessUrl(this.cfg, this.sessionId, this.enrollment);
    try {
      // Node 22+ ships a global WebSocket.
      const ws = new WebSocket(wsUrl);
      this.ws = ws;
      ws.addEventListener("open", () => {
        this.retryMs = 1000;
        this.settleOpenWaiters(true);
      });
      ws.addEventListener("close", (event) => {
        this.ws = null;
        this.settleOpenWaiters(false);
        this.onDisconnect?.();
        if (isTerminalLivenessClose(event.code)) {
          this.closed = true;
          try {
            process.stderr.write(
              "lictor: Concordia WebSocket authentication failed; reconnect disabled for this session.\n",
            );
          } catch {
            // Authentication already failed closed; diagnostic output is best-effort.
          }
          return;
        }
        if (!this.closed) this.scheduleReconnect();
      });
      ws.addEventListener("error", () => {
        // Will also fire close — let close handle reconnect.
      });
      if (this.onMessage) {
        ws.addEventListener("message", (ev) => {
          if (!this.onMessage) return;
          try {
            const raw = typeof ev.data === "string" ? ev.data : String(ev.data);
            this.onMessage(JSON.parse(raw));
          } catch {
            // Malformed messages are dropped silently — Concordia sends well-
            // formed JSON in practice.
          }
        });
      }
    } catch {
      this.scheduleReconnect();
    }
  }

  private scheduleReconnect(): void {
    if (this.closed) return;
    const delay = this.retryMs;
    this.retryMs = Math.min(this.retryMs * 2, 30_000);
    this.timer = setTimeout(() => {
      this.timer = null;
      this.connect();
    }, delay);
    // Don't keep the event loop alive for retries alone.
    this.timer.unref?.();
  }
}

export function openLiveness(
  cfg: ConcordiaConfig,
  id: string,
  enrollment: string | null,
  onMessage?: WsMessageHandler,
): LivenessHandle {
  return new LivenessHandle(cfg, id, enrollment, onMessage);
}
