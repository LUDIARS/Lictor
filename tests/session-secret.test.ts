import { test } from "node:test";
import assert from "node:assert/strict";
import { randomBytes } from "node:crypto";
import { inspect } from "node:util";
import {
  buildRegisterHeaders,
  buildSessionAuthHeaders,
  OWNER_STAMP_ENV,
  OWNER_STAMP_HEADER,
  OWNER_STAMP_MIN_LENGTH,
  redactSecrets,
  SESSION_ID_HEADER,
  SESSION_SECRET_HEADER,
  stripOwnerStampEnv,
  takeOwnerStampFromEnv,
} from "../src/session-secret.js";
import { ConcordiaClient, loadConcordiaConfig } from "../src/concordia.js";
import { tryRegisterConcordia } from "../src/concordia-session.js";
import { createCollaborationTransport } from "../src/collaboration-transport.js";
import {
  postAnswerQuestion,
  postPendingQuestion,
  postResolveQuestion,
} from "../src/ask-question-relay.js";
import { OrderedTranscriptSink } from "../src/transcript-sink.js";
import { startSidecar, type SidecarContext } from "../src/sidecar.js";
import { gatherBaseMeta } from "../src/meta.js";
import { newNotifyState } from "../src/event-reactor.js";
import { newTaskState } from "../src/task-relay.js";
import { PROVIDERS } from "../src/provider.js";
import { pinSessionIdentityEnv } from "../src/session-identity-env.js";
import { stripChildSessionEnv } from "../src/wrap.js";

/** Runtime-generated synthetic credential (never hardcoded as a literal). */
function makeRuntimeValue(byteLength = 24): string {
  return randomBytes(byteLength).toString("hex");
}

function headerValue(headers: HeadersInit | undefined, name: string): string | null {
  if (!headers) return null;
  return new Headers(headers).get(name);
}

async function withMockFetch<T>(
  mock: typeof fetch,
  run: () => Promise<T>,
): Promise<T> {
  const original = globalThis.fetch;
  globalThis.fetch = mock;
  try {
    return await run();
  } finally {
    globalThis.fetch = original;
  }
}

test("takeOwnerStampFromEnv: extracts >= 32 char stamp and removes all case-variant keys", () => {
  const stamp = makeRuntimeValue(20); // 40 hex chars >= 32
  assert.ok(stamp.length >= OWNER_STAMP_MIN_LENGTH);
  const env: NodeJS.ProcessEnv = {
    [OWNER_STAMP_ENV]: `  ${stamp}  `,
    concordia_owner_stamp: makeRuntimeValue(20),
    Concordia_Owner_Stamp: "too-short",
    PATH: "/usr/bin",
  };

  const taken = takeOwnerStampFromEnv(env);
  assert.equal(taken, stamp);
  assert.equal(Object.keys(env).some((k) => k.toUpperCase() === OWNER_STAMP_ENV), false);
  assert.equal(env.PATH, "/usr/bin");
  assert.equal(takeOwnerStampFromEnv(env), null);
});

test("takeOwnerStampFromEnv: rejects short, empty, or control-char stamps while still stripping env", () => {
  const tooShort = makeRuntimeValue(15).slice(0, OWNER_STAMP_MIN_LENGTH - 1);
  const withNewline = `${makeRuntimeValue(16)}\n${makeRuntimeValue(4)}`;

  for (const candidate of ["", "   ", tooShort, withNewline]) {
    const env: NodeJS.ProcessEnv = {
      concordia_owner_stamp: candidate,
      KEEP: "ok",
    };
    assert.equal(takeOwnerStampFromEnv(env), null);
    assert.equal("concordia_owner_stamp" in env, false);
    assert.equal(env.KEEP, "ok");
  }
});

test("stripOwnerStampEnv: removes all case variants without mutating input", () => {
  const stamp = makeRuntimeValue(20);
  const input: NodeJS.ProcessEnv = {
    [OWNER_STAMP_ENV]: stamp,
    concordia_owner_stamp: stamp,
    PATH: "/usr/bin",
  };
  const stripped = stripOwnerStampEnv(input);
  assert.equal(Object.keys(stripped).some((k) => k.toUpperCase() === OWNER_STAMP_ENV), false);
  assert.equal(stripped.PATH, "/usr/bin");
  assert.equal(input[OWNER_STAMP_ENV], stamp);
});

test("buildRegisterHeaders: attaches owner stamp only for direct launches without concordia_spawn_id", () => {
  const stamp = makeRuntimeValue(20);
  const shortStamp = makeRuntimeValue(8);

  const direct = buildRegisterHeaders({ wrapped_by: "lictor" }, stamp);
  assert.equal(direct["content-type"], "application/json");
  assert.equal(direct[OWNER_STAMP_HEADER], stamp);

  const spawned = buildRegisterHeaders({ concordia_spawn_id: "spawn-123" }, stamp);
  assert.equal(OWNER_STAMP_HEADER in spawned, false);

  const invalidStamp = buildRegisterHeaders({}, shortStamp);
  assert.equal(OWNER_STAMP_HEADER in invalidStamp, false);

  const noStamp = buildRegisterHeaders(undefined, null);
  assert.equal(OWNER_STAMP_HEADER in noStamp, false);
});

test("buildSessionAuthHeaders: emits pair only when both session id and secret are valid", () => {
  const secret = makeRuntimeValue(24);
  assert.deepEqual(buildSessionAuthHeaders("lictor-abc", secret), {
    [SESSION_ID_HEADER]: "lictor-abc",
    [SESSION_SECRET_HEADER]: secret,
  });
  assert.deepEqual(buildSessionAuthHeaders("lictor-abc", null), {});
  assert.deepEqual(buildSessionAuthHeaders("lictor-abc", "   "), {});
  assert.deepEqual(buildSessionAuthHeaders(null, secret), {});
  assert.deepEqual(buildSessionAuthHeaders("lictor-abc", `${secret}\r\n`), {});
});

test("ConcordiaClient.register: sends owner stamp only on direct launch and never in body/metadata", {
  concurrency: false,
}, async () => {
  const stamp = makeRuntimeValue(20);
  const captured: Array<{ headers: HeadersInit | undefined; body: string }> = [];

  await withMockFetch((async (_url, init) => {
    captured.push({ headers: init?.headers, body: String(init?.body ?? "") });
    return Response.json({ session: { id: "lictor-direct" }, persona: null });
  }) as typeof fetch, async () => {
    const directClient = new ConcordiaClient(loadConcordiaConfig({ CONCORDIA_PORT: "11111" }));
    await directClient.register(
      {
        id: "lictor-direct",
        provider: "claude-code",
        repo_path: "E:/repo",
        repo_origin: null,
        host: "host",
        metadata: { wrapped_by: "lictor" },
      },
      { ownerStamp: stamp },
    );

    const spawnedClient = new ConcordiaClient(loadConcordiaConfig({ CONCORDIA_PORT: "11111" }));
    await spawnedClient.register(
      {
        id: "lictor-spawned",
        provider: "claude-code",
        repo_path: "E:/repo",
        repo_origin: null,
        host: "host",
        metadata: { wrapped_by: "lictor", concordia_spawn_id: "run-xyz" },
      },
      { ownerStamp: stamp },
    );
  });

  assert.equal(captured.length, 2);
  assert.equal(headerValue(captured[0].headers, OWNER_STAMP_HEADER), stamp);
  assert.equal(captured[0].body.includes(stamp), false);
  assert.equal(headerValue(captured[1].headers, OWNER_STAMP_HEADER), null);
  assert.equal(captured[1].body.includes(stamp), false);
});

test("ConcordiaClient: retains session_secret in memory and attaches it to all subsequent requests", {
  concurrency: false,
}, async () => {
  const secret = makeRuntimeValue(24);
  const requests: Array<{ method: string; path: string; headers: HeadersInit | undefined; body: string | null }> = [];
  const client = new ConcordiaClient(loadConcordiaConfig({ CONCORDIA_PORT: "11111" }));

  await withMockFetch((async (url, init) => {
    const u = new URL(String(url));
    requests.push({
      method: init?.method ?? "GET",
      path: u.pathname,
      headers: init?.headers,
      body: init?.body ? String(init.body) : null,
    });
    if (u.pathname === "/v1/sessions" && init?.method === "POST") {
      return Response.json({
        session: { id: "lictor-sec-1" },
        persona: null,
        session_secret: secret,
      });
    }
    return Response.json({ ok: true, tasks: [], conflicts: [] });
  }) as typeof fetch, async () => {
    await client.register({
      id: "lictor-sec-1",
      provider: "claude-code",
      repo_path: "E:/repo",
      repo_origin: null,
      host: "host",
    });

    assert.equal(client.hasSessionSecret(), true);
    assert.deepEqual(client.sessionAuthHeaders("lictor-sec-1"), {
      [SESSION_ID_HEADER]: "lictor-sec-1",
      [SESSION_SECRET_HEADER]: secret,
    });
    assert.deepEqual(client.sessionAuthHeaders("lictor-other"), {});

    // Exercise delegation, cloud-work, taskflow, session patch/event/chat/proxy calls.
    await client.invokeDelegation("lictor-sec-1", { call_name: "neon", parent_session_id: "spoofed" });
    await client.submitCloudWorkRun("lictor-sec-1", { attemptId: "a1", session_id: "spoofed" });
    await client.createTaskflowTask("lictor-sec-1", { title: "t1", session_id: "spoofed" });
    await client.patchSession("lictor-sec-1", { current_task: "work" });
    await client.event("lictor-sec-1", { kind: "user_activity" });
    await client.chat({ channel: "chitchat", text: "hi", author_label: "a", session_id: "lictor-sec-1" });
    await client.bindImplementation("lictor-sec-1", { cwd: "E:/repo", task: "fix" });
    await client.submitDirectLocalPr("lictor-sec-1", { repo_path: "E:/repo", branch: "feat/x" });
    await client.conflicts({ repo: "E:/repo", excludeSession: "lictor-sec-1" });
    await client.unregister("lictor-sec-1");
  });

  // Registration itself does not send a session secret.
  assert.equal(requests[0].path, "/v1/sessions");
  assert.equal(headerValue(requests[0].headers, SESSION_SECRET_HEADER), null);

  // Every subsequent request carries x-concordia-session-id + x-concordia-session-secret.
  const followups = requests.slice(1);
  assert.equal(followups.length, 10);
  for (const req of followups) {
    assert.equal(headerValue(req.headers, SESSION_ID_HEADER), "lictor-sec-1", req.path);
    assert.equal(headerValue(req.headers, SESSION_SECRET_HEADER), secret, req.path);
  }

  // Authoritative session stamping on delegation / cloud-work / taskflow bodies.
  assert.equal(JSON.parse(followups[0].body!).parent_session_id, "lictor-sec-1");
  assert.equal(JSON.parse(followups[1].body!).session_id, "lictor-sec-1");
  assert.equal(JSON.parse(followups[2].body!).session_id, "lictor-sec-1");

  // Private field prevents accidental leakage via JSON, keys, or util.inspect.
  assert.equal(JSON.stringify(client).includes(secret), false);
  assert.equal(inspect(client).includes(secret), false);
  assert.equal(Object.keys(client).some((k) => k.toLowerCase().includes("secret")), false);
});

test("ConcordiaClient: works with legacy Concordia responses that omit session_secret", {
  concurrency: false,
}, async () => {
  const headersSeen: Array<HeadersInit | undefined> = [];
  const client = new ConcordiaClient(loadConcordiaConfig({ CONCORDIA_PORT: "11111" }));

  await withMockFetch((async (url, init) => {
    headersSeen.push(init?.headers);
    if (String(url).endsWith("/v1/sessions")) {
      return Response.json({ session: { id: "lictor-legacy" }, persona: null });
    }
    return Response.json({ ok: true });
  }) as typeof fetch, async () => {
    await client.register({
      id: "lictor-legacy",
      provider: "claude-code",
      repo_path: "E:/repo",
      repo_origin: null,
      host: "host",
    });
    assert.equal(client.hasSessionSecret(), false);
    assert.deepEqual(client.sessionAuthHeaders(), {});
    await client.patchSession("lictor-legacy", { current_task: "legacy" });
    await client.event("lictor-legacy", { kind: "ping" });
  });

  for (const headers of headersSeen) {
    assert.equal(headerValue(headers, SESSION_SECRET_HEADER), null);
  }
});

test("ConcordiaClient: redacts owner stamp and session secret from error messages", {
  concurrency: false,
}, async () => {
  const stamp = makeRuntimeValue(20);
  const secret = makeRuntimeValue(24);
  const client = new ConcordiaClient(loadConcordiaConfig({ CONCORDIA_PORT: "11111" }));

  await withMockFetch((async () => {
    return new Response(`rejected stamp=${stamp}`, { status: 403 });
  }) as typeof fetch, async () => {
    await assert.rejects(
      client.register(
        { id: "lictor-err", provider: "claude-code", repo_path: "E:/repo", repo_origin: null, host: "host" },
        { ownerStamp: stamp },
      ),
      (err: Error) => {
        assert.equal(err.message.includes(stamp), false);
        assert.match(err.message, /\[REDACTED\]/);
        return true;
      },
    );
  });

  await withMockFetch((async (url) => {
    if (String(url).endsWith("/v1/sessions")) {
      return Response.json({ session: { id: "lictor-err2" }, session_secret: secret });
    }
    return new Response(`bad secret=${secret}`, { status: 403 });
  }) as typeof fetch, async () => {
    await client.register({
      id: "lictor-err2",
      provider: "claude-code",
      repo_path: "E:/repo",
      repo_origin: null,
      host: "host",
    });
    await assert.rejects(
      client.event("lictor-err2", { kind: "test" }),
      (err: Error) => {
        assert.equal(err.message.includes(secret), false);
        assert.match(err.message, /\[REDACTED\]/);
        return true;
      },
    );
  });

  // The 200-character preview must not cut a secret in half and leave the first part readable.
  await withMockFetch((async () => new Response("x".repeat(190) + secret, { status: 500 })) as typeof fetch, async () => {
    await assert.rejects(
      client.event("lictor-err2", { kind: "test" }),
      (err: Error) => !err.message.includes(secret.slice(0, 8)),
    );
  });

  assert.equal(redactSecrets(`a ${secret} b ${stamp}`, [secret, stamp]), "a [REDACTED] b [REDACTED]");
});

test("tryRegisterConcordia: forwards ownerStamp only when enrollment is null and hides secrets on failure", {
  concurrency: false,
}, async () => {
  const stamp = makeRuntimeValue(20);
  const secret = makeRuntimeValue(24);
  const originalWebSocket = globalThis.WebSocket;
  const originalStderrWrite = process.stderr.write;

  class FakeWebSocket {
    static readonly OPEN = 1;
    readyState = 1;
    private readonly listeners = new Map<string, Array<() => void>>();
    constructor(readonly _url: string) {
      queueMicrotask(() => {
        for (const fn of this.listeners.get("open") ?? []) fn();
      });
    }
    addEventListener(type: string, fn: () => void): void {
      const list = this.listeners.get(type) ?? [];
      list.push(fn);
      this.listeners.set(type, list);
    }
    close(): void {
      this.readyState = 3;
    }
  }

  let stderr = "";
  const seenHeaders: Array<HeadersInit | undefined> = [];

  try {
    globalThis.WebSocket = FakeWebSocket as unknown as typeof WebSocket;
    process.stderr.write = ((chunk: string | Uint8Array) => {
      stderr += String(chunk);
      return true;
    }) as typeof process.stderr.write;

    await withMockFetch((async (_url, init) => {
      seenHeaders.push(init?.headers);
      return Response.json({
        session: { id: "lictor-ok" },
        persona: null,
        session_secret: secret,
      });
    }) as typeof fetch, async () => {
      const meta = gatherBaseMeta();
      const directSlot = await tryRegisterConcordia(meta, PROVIDERS.claude, {}, {
        ownerStamp: stamp,
        env: { CONCORDIA_PORT: "11111" },
      });
      assert.ok(directSlot);
      assert.equal(directSlot.enrollment, null);
      assert.equal(headerValue(seenHeaders[0], OWNER_STAMP_HEADER), stamp);
      assert.deepEqual(directSlot.getSessionAuthHeaders(), {
        [SESSION_ID_HEADER]: directSlot.id,
        [SESSION_SECRET_HEADER]: secret,
      });
      assert.equal(JSON.stringify({ id: directSlot.id, meta }).includes(secret), false);
      assert.equal(JSON.stringify({ id: directSlot.id, meta }).includes(stamp), false);
      directSlot.channel.close();

      const spawnSlot = await tryRegisterConcordia(meta, PROVIDERS.claude, {}, {
        ownerStamp: stamp,
        env: {
          CONCORDIA_PORT: "11111",
          CONCORDIA_SPAWN_ID: "spawn-1",
          CONCORDIA_SPAWN_CWD_MODE: "provided",
        },
      });
      assert.ok(spawnSlot);
      assert.equal(spawnSlot.enrollment, "spawn-1");
      assert.equal(headerValue(seenHeaders[1], OWNER_STAMP_HEADER), null);
      spawnSlot.channel.close();
    });

    await withMockFetch((async () => {
      return new Response(`denied ${stamp}`, { status: 403 });
    }) as typeof fetch, async () => {
      const meta = gatherBaseMeta();
      const failed = await tryRegisterConcordia(meta, PROVIDERS.claude, {}, {
        ownerStamp: stamp,
        env: { CONCORDIA_PORT: "11111" },
      });
      assert.equal(failed, null);
      assert.equal(stderr.includes(stamp), false);
    });
  } finally {
    globalThis.WebSocket = originalWebSocket;
    process.stderr.write = originalStderrWrite;
  }
});

test("sidecar: proxies delegation/cloud-work/taskflow with session secret and never exposes secrets", {
  concurrency: false,
}, async () => {
  const secret = makeRuntimeValue(24);
  const client = new ConcordiaClient(loadConcordiaConfig({ CONCORDIA_PORT: "11111" }));
  const upstream: Array<{ path: string; headers: HeadersInit | undefined; body: Record<string, unknown> }> = [];

  await withMockFetch((async (url, init) => {
    const u = new URL(String(url));
    if (u.pathname === "/v1/sessions") {
      return Response.json({ session: { id: "lictor-sidecar-1" }, session_secret: secret });
    }
    upstream.push({
      path: u.pathname,
      headers: init?.headers,
      body: JSON.parse(String(init?.body ?? "{}")) as Record<string, unknown>,
    });
    if (u.pathname === "/v1/delegation/invoke") {
      return Response.json({ ok: true, run: { id: "r1" } }, { status: 202 });
    }
    if (u.pathname === "/v1/cloud-work/runs") {
      return Response.json({ error: `echo ${secret}` }, { status: 403 });
    }
    return Response.json({ reference: "actio:t1" }, { status: 201 });
  }) as typeof fetch, async () => {
    await client.register({
      id: "lictor-sidecar-1",
      provider: "claude-code",
      repo_path: "E:/repo",
      repo_origin: null,
      host: "host",
    });

    const ctx: SidecarContext = {
      meta: gatherBaseMeta(),
      titleState: { manualOverride: null },
      concordia: client,
      sessionId: "lictor-sidecar-1",
      roleLabel: null,
      injector: null,
      ptyWriter: null,
      notifyState: newNotifyState(),
      conflictState: { count: 0, titleMark: null },
      taskState: newTaskState(),
      activeRepoState: { lastActive: null, lastList: [] },
      getClaudeSessionId: null,
      getTranscript: null,
      repinTranscript: null,
      forceExit: null,
      requestGracefulExit: null,
    };
    const sidecar = await startSidecar(ctx);
    const originalFetch = globalThis.fetch;
    try {
      // Hit real local sidecar with Node's original fetch while keeping upstream mock for Concordia.
      const localFetch = async (path: string, init?: RequestInit) => {
        const res = await new Promise<{ status: number; text: string }>((resolve, reject) => {
          import("node:http").then(({ default: http }) => {
            const body = typeof init?.body === "string" ? init.body : undefined;
            const req = http.request(
              {
                hostname: "127.0.0.1",
                port: sidecar.port,
                path,
                method: init?.method ?? "GET",
                headers: body ? { "content-type": "application/json", "content-length": Buffer.byteLength(body) } : undefined,
              },
              (res) => {
                const chunks: Buffer[] = [];
                res.on("data", (c: Buffer) => chunks.push(c));
                res.on("end", () => resolve({ status: res.statusCode ?? 0, text: Buffer.concat(chunks).toString("utf8") }));
              },
            );
            req.on("error", reject);
            if (body) req.end(body);
            else req.end();
          }, reject);
        });
        return res;
      };

      const r1 = await localFetch("/v1/delegation/invoke", {
        method: "POST",
        body: JSON.stringify({ call_name: "neon", parent_session_id: "spoofed" }),
      });
      assert.equal(r1.status, 202);

      const r2 = await localFetch("/v1/cloud-work/runs", {
        method: "POST",
        body: JSON.stringify({ attemptId: "a1", session_id: "spoofed" }),
      });
      assert.equal(r2.status, 403);
      assert.equal(r2.text.includes(secret), false);
      assert.match(r2.text, /\[REDACTED\]/);

      const r3 = await localFetch("/v1/taskflow/tasks", {
        method: "POST",
        body: JSON.stringify({ title: "t", session_id: "spoofed" }),
      });
      assert.equal(r3.status, 201);

      const metaRes = await localFetch("/v1/meta");
      const sessionRes = await localFetch("/v1/concordia/session");
      assert.equal(metaRes.text.includes(secret), false);
      assert.equal(sessionRes.text.includes(secret), false);
    } finally {
      globalThis.fetch = originalFetch;
      sidecar.close();
    }
  });

  assert.equal(upstream.length, 3);
  assert.equal(upstream[0].path, "/v1/delegation/invoke");
  assert.equal(upstream[0].body.parent_session_id, "lictor-sidecar-1");
  assert.equal(upstream[1].path, "/v1/cloud-work/runs");
  assert.equal(upstream[1].body.session_id, "lictor-sidecar-1");
  assert.equal(upstream[2].path, "/v1/taskflow/tasks");
  assert.equal(upstream[2].body.session_id, "lictor-sidecar-1");
  for (const call of upstream) {
    assert.equal(headerValue(call.headers, SESSION_ID_HEADER), "lictor-sidecar-1");
    assert.equal(headerValue(call.headers, SESSION_SECRET_HEADER), secret);
  }
});

test("sidecar: returns 503 on delegation/cloud-work/taskflow when Concordia is unregistered", async () => {
  const ctx: SidecarContext = {
    meta: gatherBaseMeta(),
    titleState: { manualOverride: null },
    concordia: null,
    sessionId: null,
    roleLabel: null,
    injector: null,
    ptyWriter: null,
    notifyState: newNotifyState(),
    conflictState: { count: 0, titleMark: null },
    taskState: newTaskState(),
    activeRepoState: { lastActive: null, lastList: [] },
    getClaudeSessionId: null,
    getTranscript: null,
    repinTranscript: null,
    forceExit: null,
    requestGracefulExit: null,
  };
  const sidecar = await startSidecar(ctx);
  try {
    for (const path of ["/v1/delegation/invoke", "/v1/cloud-work/runs", "/v1/taskflow/tasks"]) {
      const res = await fetch(`http://127.0.0.1:${sidecar.port}${path}`, {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({}),
      });
      assert.equal(res.status, 503, path);
    }
  } finally {
    sidecar.close();
  }
});

test("auxiliary Concordia transports forward session auth headers", { concurrency: false }, async () => {
  const secret = makeRuntimeValue(24);
  const authHeaders = buildSessionAuthHeaders("lictor-aux", secret);
  const seen: Array<HeadersInit | undefined> = [];

  const transport = createCollaborationTransport(
    "http://127.0.0.1:11111",
    (async (_url, init) => {
      seen.push(init?.headers);
      return Response.json({ runs: [], limit: 500 });
    }) as typeof fetch,
    () => authHeaders,
  );
  await transport.list("lictor-aux", new AbortController().signal);

  const sink = new OrderedTranscriptSink({
    baseUrl: "http://127.0.0.1:11111",
    sessionId: "lictor-aux",
    getHeaders: () => authHeaders,
    fetchFn: (async (_url, init) => {
      seen.push(init?.headers);
      return Response.json({ persisted: true });
    }) as typeof fetch,
  });
  await sink.post("text", { role: "assistant", text: "ok" });

  await withMockFetch((async (_url, init) => {
    seen.push(init?.headers);
    return Response.json({ question_id: 7 });
  }) as typeof fetch, async () => {
    await postPendingQuestion("http://127.0.0.1:11111", "lictor-aux", {
      id: "t1",
      question: "q?",
      options: ["a"],
    }, authHeaders);
    await postAnswerQuestion("http://127.0.0.1:11111", "lictor-aux", {
      question_id: 7,
      answer_index: 0,
    }, authHeaders);
    await postResolveQuestion("http://127.0.0.1:11111", "lictor-aux", 7, authHeaders);
  });

  assert.equal(seen.length, 5);
  for (const h of seen) {
    assert.equal(headerValue(h, SESSION_ID_HEADER), "lictor-aux");
    assert.equal(headerValue(h, SESSION_SECRET_HEADER), secret);
  }
});

test("child process env pipeline never leaks CONCORDIA_OWNER_STAMP or session secret", () => {
  const stamp = makeRuntimeValue(20);
  const secret = makeRuntimeValue(24);
  const parentEnv: NodeJS.ProcessEnv = {
    [OWNER_STAMP_ENV]: stamp,
    concordia_owner_stamp: stamp,
    PATH: "/usr/bin",
    LICTOR_SESSION_ID: "lictor-old",
  };

  const taken = takeOwnerStampFromEnv(parentEnv);
  assert.equal(taken, stamp);

  // Even if a case variant re-appeared in env before spawn, stripOwnerStampEnv removes it.
  const childEnv = stripOwnerStampEnv(
    pinSessionIdentityEnv(
      stripChildSessionEnv({ ...parentEnv, Concordia_Owner_Stamp: stamp }, PROVIDERS.claude),
      "lictor-new",
    ),
  );
  assert.equal(Object.keys(childEnv).some((k) => k.toUpperCase() === OWNER_STAMP_ENV), false);
  assert.equal(Object.values(childEnv).some((v) => v === stamp || v === secret), false);
  assert.equal(childEnv.LICTOR_SESSION_ID, "lictor-new");
  assert.equal(childEnv.CONCORDIA_SESSION_ID, "lictor-new");
});
