/**
 * 回帰テスト: 登録から dispatch 準備までの間に届いた inject が消えないこと
 * (actio:91cd06f8-8293-48af-b074-dc860afe45e7)。
 *
 * 擬似 Concordia の WebSocket サーバへ実際に接続し、 reactor → 起動直後の保留ゲートまで
 * 本物を通す。 claude は起動しない。
 */
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { createServer } from "node:http";
import type { AddressInfo } from "node:net";
import type { Duplex } from "node:stream";
import { setTimeout as sleep } from "node:timers/promises";
import { ConcordiaClient } from "../src/concordia.js";
import { newNotifyState, reactToEvent } from "../src/event-reactor.js";
import type { InjectDrop } from "../src/inject-report.js";
import { openSessionChannel } from "../src/session-channel.js";
import { createStartupInjectGate, holdAnswerUntilReady } from "../src/startup-inject-gate.js";

const OWN = "lictor-own";

/** server → client の text frame (mask なし、 64 KiB 未満)。 */
function textFrame(text: string): Buffer {
  const body = Buffer.from(text, "utf8");
  const header = body.length < 126
    ? Buffer.from([0x81, body.length])
    : Buffer.from([0x81, 126, body.length >> 8, body.length & 0xff]);
  return Buffer.concat([header, body]);
}

async function startFakeConcordia(onConnection: (send: (event: unknown) => void) => void) {
  const sockets: Duplex[] = [];
  const server = createServer();
  server.on("upgrade", (req, socket) => {
    const accept = createHash("sha1")
      .update(`${req.headers["sec-websocket-key"]}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)
      .digest("base64");
    socket.write(
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
      + `Sec-WebSocket-Accept: ${accept}\r\n\r\n`,
    );
    sockets.push(socket);
    socket.on("error", () => undefined);
    // client の close frame には TCP の切断で応える。
    socket.on("data", (data: Buffer) => { if ((data[0] & 0x0f) === 0x8) socket.destroy(); });
    onConnection((event) => socket.write(textFrame(JSON.stringify(event))));
  });
  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
  const { port } = server.address() as AddressInfo;
  return {
    client: new ConcordiaClient({
      host: "127.0.0.1", port, baseUrl: `http://127.0.0.1:${port}`, enabled: true,
    }),
    connections: () => sockets.length,
    send: (event: unknown) => sockets.at(-1)?.write(textFrame(JSON.stringify(event))),
    close: () => {
      for (const socket of sockets) socket.destroy();
      server.close();
    },
  };
}

async function until(condition: () => boolean, label: string): Promise<void> {
  const deadline = Date.now() + 5_000;
  while (!condition()) {
    if (Date.now() > deadline) assert.fail(`timed out waiting for ${label}`);
    await sleep(5);
  }
}

const inject = (text: string, target = OWN) =>
  ({ type: "session.inject", target_session_id: target, text, source: "auto:startup" });

test("session-channel: injects sent right after registration are delivered after dispatch attaches", async () => {
  const received: string[] = [];
  const concordia = await startFakeConcordia((send) => {
    send({ type: "hello", session_id: OWN, registered: true });
    send(inject("[Cc Session policy]"));
    send({ type: "transcript.frame", target_session_id: "lictor-other" });
    send(inject("other session", "lictor-other"));
    send(inject("【リポ担当】依頼文"));
  });
  const drops: InjectDrop[] = [];
  const channel = openSessionChannel(concordia.client, OWN, null, {
    onDrop: (drop) => drops.push(drop),
    log: (message) => received.push(message),
  });
  const delivered: Array<[string, string | null | undefined]> = [];
  const gate = createStartupInjectGate({
    deliver: (text, source) => delivered.push([text, source]),
    isBooted: () => true,
    settleMs: 0,
    pollMs: 5,
    providerName: "claude",
  });
  try {
    assert.equal(await channel.waitUntilOpen(5_000), true);
    // dispatch がまだ無い間に 2 件とも届く。
    await until(() => received.filter((m) => m.includes("holding session.inject")).length === 2, "held injects");
    assert.deepEqual(delivered, []);

    const seen: unknown[] = [];
    channel.attach({
      onMessage: (message) => {
        seen.push((message as { type: string }).type);
        reactToEvent(message, {
          meta: {} as never,
          titleState: { manualOverride: null },
          notifyState: newNotifyState(),
          conflictMark: () => null,
          refreshAutoTitle: () => undefined,
          ownSessionId: OWN,
          onPendingTaskHint: () => undefined,
          onInject: (text, source) => gate.submit(text, source),
        });
      },
    });
    assert.deepEqual(seen, ["hello", "session.inject", "session.inject"]);
    concordia.send(inject("後から送った依頼"));
    gate.noteOutput("tui ready");

    await until(() => delivered.length === 3, "delivery");
    assert.deepEqual(delivered, [
      ["[Cc Session policy]", "auto:startup"],
      ["【リポ担当】依頼文", "auto:startup"],
      ["後から送った依頼", "auto:startup"],
    ]);
    assert.equal(concordia.connections(), 1, "the socket must not be replaced on attach");
    assert.deepEqual(drops, []);
  } finally {
    channel.close();
    gate.stop();
    concordia.close();
  }
});

test("session-channel: an answer sent before dispatch attaches waits for the TUI", async () => {
  const concordia = await startFakeConcordia((send) => {
    send({ type: "question.answered", target_session_id: OWN, question_id: 7,
      answer_index: 0, answer_text: "進める" });
  });
  const log: string[] = [];
  const channel = openSessionChannel(concordia.client, OWN, null, {
    onDrop: () => assert.fail("must not drop"),
    log: (message) => log.push(message),
  });
  const delivered: string[] = [];
  const gate = createStartupInjectGate({
    deliver: (text) => delivered.push(text),
    isBooted: () => true,
    settleMs: 0,
    pollMs: 5,
    providerName: "claude",
  });
  try {
    await until(() => log.some((m) => m.includes("holding question.answered")), "held answer");
    channel.attach({
      onMessage: (message) => reactToEvent(message, {
        meta: {} as never,
        titleState: { manualOverride: null },
        notifyState: newNotifyState(),
        conflictMark: () => null,
        refreshAutoTitle: () => undefined,
        ownSessionId: OWN,
        onPendingTaskHint: () => undefined,
        onAnswerQuestion: ({ text }) => {
          assert.equal(holdAnswerUntilReady(gate, { text, isTuiQuestion: false }), true);
        },
      }),
    });
    gate.noteOutput("tui ready");
    await until(() => delivered.length === 1, "delivery");
    assert.deepEqual(delivered, ["進める"]);
  } finally {
    channel.close();
    gate.stop();
    concordia.close();
  }
});

test("session-channel: closing before dispatch attaches reports the held inject without its body", async () => {
  const concordia = await startFakeConcordia((send) => send(inject("secret body")));
  const drops: InjectDrop[] = [];
  const log: string[] = [];
  const channel = openSessionChannel(concordia.client, OWN, null, {
    onDrop: (drop) => drops.push(drop),
    log: (message) => log.push(message),
  });
  try {
    await until(() => log.length > 0, "held inject");
    channel.close();
    assert.deepEqual(drops, [{
      stage: "pre_attach", reason: "session_ending", eventType: "session.inject",
      source: "auto:startup", chars: "secret body".length,
    }]);
  } finally {
    channel.close();
    concordia.close();
  }
});

test("session-channel: an unreachable Concordia does not block startup", async () => {
  const concordia = await startFakeConcordia(() => undefined);
  concordia.close();
  const channel = openSessionChannel(concordia.client, OWN, null, { onDrop: () => undefined });
  try {
    assert.equal(await channel.waitUntilOpen(5_000), false);
  } finally {
    channel.close();
  }
});
