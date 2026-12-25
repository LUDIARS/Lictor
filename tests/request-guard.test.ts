import { test } from "node:test";
import assert from "node:assert/strict";
import { request } from "node:http";
import { gatherBaseMeta } from "../src/meta.js";
import { requestRefusal } from "../src/request-guard.js";
import { startSidecar, type SidecarContext } from "../src/sidecar.js";

test("loopback の Host で Origin の無い要求は通す", () => {
  for (const host of ["127.0.0.1:4321", "LocalHost:4321", "localhost"]) assert.equal(requestRefusal({ host }), null);
});

test("loopback でない Host と、 Host の無い要求は断る", () => {
  for (const host of ["example.test:4321", "127.0.0.1.example.test", "localhost:4321x", "", "[::1]:4321", undefined]) {
    assert.equal(requestRefusal({ host }), "host_not_allowed", String(host));
  }
});

test("Origin の付いた要求は、 値にかかわらず断る", () => {
  for (const origin of ["https://example.test", "null", "", "http://127.0.0.1:4321"]) {
    assert.equal(requestRefusal({ host: "127.0.0.1:4321", origin }), "origin_not_allowed", origin);
  }
});

function context(typed: string[]): SidecarContext {
  return {
    meta: gatherBaseMeta(),
    titleState: { manualOverride: null },
    concordia: null,
    sessionId: null,
    roleLabel: null,
    injector: null,
    ptyWriter: (data: string) => void typed.push(data),
    notifyState: { mark: null, expiresAt: null },
    conflictState: { count: 0, titleMark: null },
    taskState: { branch: null, desc: null, updatedAt: null },
    activeRepoState: { lastActive: null, lastList: [] },
    getClaudeSessionId: null,
    getTranscript: null,
    repinTranscript: null,
    forceExit: null,
    requestGracefulExit: null,
  };
}

function post(port: number, headers: Record<string, string>): Promise<{ status: number; body: string }> {
  return new Promise((resolve, reject) => {
    const req = request({ host: "127.0.0.1", port, path: "/v1/keys", method: "POST", headers }, (res) => {
      let body = "";
      res.setEncoding("utf8").on("data", (chunk: string) => (body += chunk));
      res.on("end", () => resolve({ status: res.statusCode ?? 0, body }));
    });
    req.on("error", reject);
    req.end(JSON.stringify({ data: "x" }));
  });
}

test("断った要求は pty に届かず、 fetch と curl の形の要求は届く", async () => {
  const typed: string[] = [];
  const sidecar = await startSidecar(context(typed));
  try {
    assert.deepEqual(await post(sidecar.port, { origin: "https://example.test" }), {
      status: 403,
      body: '{"error":"origin_not_allowed"}',
    });
    assert.deepEqual(await post(sidecar.port, { host: "example.test" }), {
      status: 403,
      body: '{"error":"host_not_allowed"}',
    });
    assert.deepEqual(typed, []);
    assert.equal((await post(sidecar.port, { "content-type": "application/x-www-form-urlencoded" })).status, 200);
    const viaFetch = await fetch(`http://127.0.0.1:${sidecar.port}/v1/keys`, { method: "POST", body: '{"data":"y"}' });
    assert.equal(viaFetch.status, 200);
    assert.deepEqual(typed, ["x", "y"]);
  } finally {
    sidecar.close();
  }
});
