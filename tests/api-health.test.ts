import { test } from "node:test";
import assert from "node:assert/strict";
import { startSidecar, type SidecarContext } from "../src/sidecar.js";
import { gatherBaseMeta } from "../src/meta.js";
import { LICTOR_VERSION } from "../src/version.js";

function createContext(): SidecarContext {
  return {
    meta: gatherBaseMeta(),
    titleState: { manualOverride: null },
    concordia: null,
    sessionId: null,
    roleLabel: null,
    injector: null,
    ptyWriter: null,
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

test("GET /api/health は共通の形で返し、 親から受け継いだ版を名乗らない", async () => {
  const inherited = process.env.EXCUBITOR_SERVICE_VERSION;
  process.env.EXCUBITOR_SERVICE_VERSION = "9.9.9-parent";
  const sidecar = await startSidecar(createContext());
  try {
    const res = await fetch(`http://127.0.0.1:${sidecar.port}/api/health`);
    assert.equal(res.status, 200);
    assert.deepEqual(await res.json(), { ok: true, service: "lictor", version: LICTOR_VERSION });
  } finally {
    await sidecar.close();
    if (inherited === undefined) delete process.env.EXCUBITOR_SERVICE_VERSION;
    else process.env.EXCUBITOR_SERVICE_VERSION = inherited;
  }
});
