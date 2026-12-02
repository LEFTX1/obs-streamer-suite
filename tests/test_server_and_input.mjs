import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";

import {
  DEFAULT_INPUT_CONFIG,
  createInputHub,
  sanitizeInputConfig,
} from "../overlay/lib/input-hub.mjs";

const REPO_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

function connectTestWs(port, pathname) {
  return new Promise((resolve, reject) => {
    const socket = net.createConnection({ host: "127.0.0.1", port }, () => {
      const key = crypto.randomBytes(16).toString("base64");
      socket.write(
        `GET ${pathname} HTTP/1.1\r\n` +
          `Host: 127.0.0.1:${port}\r\n` +
          "Upgrade: websocket\r\n" +
          "Connection: Upgrade\r\n" +
          `Sec-WebSocket-Key: ${key}\r\n` +
          "Sec-WebSocket-Version: 13\r\n\r\n"
      );
    });

    let handshakeDone = false;
    let buf = Buffer.alloc(0);
    const messages = [];
    const waiters = [];

    function dispatch(text) {
      let parsed = text;
      try {
        parsed = JSON.parse(text);
      } catch {}
      messages.push(parsed);
      for (let i = waiters.length - 1; i >= 0; i--) {
        if (waiters[i].pred(parsed)) {
          const w = waiters.splice(i, 1)[0];
          clearTimeout(w.timer);
          w.resolve(parsed);
        }
      }
    }

    function drainFrames() {
      while (buf.length >= 2) {
        const len7 = buf[1] & 0x7f;
        let offset = 2;
        let len = len7;
        if (len7 === 126) {
          if (buf.length < 4) return;
          len = buf.readUInt16BE(2);
          offset = 4;
        } else if (len7 === 127) {
          if (buf.length < 10) return;
          len = Number(buf.readBigUInt64BE(2));
          offset = 10;
        }
        if (buf.length < offset + len) return;
        const opcode = buf[0] & 0x0f;
        const payload = buf.subarray(offset, offset + len);
        buf = buf.subarray(offset + len);
        if (opcode === 0x1) dispatch(payload.toString("utf8"));
      }
    }

    socket.on("data", (chunk) => {
      buf = Buffer.concat([buf, chunk]);
      if (!handshakeDone) {
        const hdrEnd = buf.indexOf("\r\n\r\n");
        if (hdrEnd === -1) return;
        const hdr = buf.subarray(0, hdrEnd).toString("utf8");
        buf = buf.subarray(hdrEnd + 4);
        if (!hdr.includes("101")) {
          reject(new Error(`WS handshake failed: ${hdr}`));
          return;
        }
        handshakeDone = true;
        drainFrames();
        resolve({
          socket,
          messages,
          sendJson(obj) {
            const payload = Buffer.from(JSON.stringify(obj), "utf8");
            const mask = crypto.randomBytes(4);
            const hdrBuf =
              payload.length <= 125
                ? Buffer.from([0x81, 0x80 | payload.length])
                : (() => {
                    const b = Buffer.alloc(4);
                    b[0] = 0x81;
                    b[1] = 0x80 | 126;
                    b.writeUInt16BE(payload.length, 2);
                    return b;
                  })();
            const masked = Buffer.alloc(payload.length);
            for (let i = 0; i < payload.length; i++) {
              masked[i] = payload[i] ^ mask[i % 4];
            }
            socket.write(Buffer.concat([hdrBuf, mask, masked]));
          },
          waitFor(pred, timeoutMs = 3000) {
            for (const m of messages) {
              if (pred(m)) return Promise.resolve(m);
            }
            return new Promise((res, rej) => {
              const timer = setTimeout(() => {
                rej(new Error("Timed out waiting for WS message"));
              }, timeoutMs);
              waiters.push({ pred, resolve: res, timer });
            });
          },
          close() {
            try {
              socket.destroy();
            } catch {}
          },
        });
      } else {
        drainFrames();
      }
    });

    socket.on("error", reject);
  });
}

test("sanitizeInputConfig clamps ranges and validates themes/layouts", () => {
  const clean = sanitizeInputConfig(
    {
      layout: "ow-combat",
      theme: "neon-purple",
      accent: "#abc123",
      pressBg: "not-a-color",
      scale: 999,
      keyboardScale: 10,
      mouseScale: 500,
      slant: -10,
      mouseGap: 300,
      borderWidth: 2.4,
      glow: 150,
      overallOpacity: 8,
      idleOpacity: -12,
      idleDelayMs: 25000,
      idleFill: 99,
      mouseBodyOpacity: 100,
      fadeMs: 900,
      showMouse: false,
      moveSensitivity: 999,
      bpmSync: true,
      editorId: "inp-test-client",
    },
    DEFAULT_INPUT_CONFIG
  );

  assert.equal(clean.layout, "ow-combat");
  assert.equal(clean.theme, "neon-purple");
  assert.equal(clean.accent, "#abc123");
  assert.equal(clean.pressBg, DEFAULT_INPUT_CONFIG.pressBg);
  assert.equal(clean.scale, 200);
  assert.equal(clean.keyboardScale, 50);
  assert.equal(clean.mouseScale, 200);
  assert.equal(DEFAULT_INPUT_CONFIG.keyboardScale, 100);
  assert.equal(DEFAULT_INPUT_CONFIG.mouseScale, 100);
  assert.equal(clean.slant, 0);
  assert.equal(clean.mouseGap, 180);
  assert.equal(clean.borderWidth, 2.5);
  assert.equal(clean.glow, 100);
  assert.equal(clean.overallOpacity, 15);
  assert.equal(clean.idleOpacity, 0);
  assert.equal(clean.idleDelayMs, 15000);
  assert.equal(clean.idleFill, 85);
  assert.equal(clean.mouseBodyOpacity, 50);
  assert.equal(DEFAULT_INPUT_CONFIG.mouseBodyOpacity, 50);
  assert.equal(clean.fadeMs, 350);
  assert.equal(clean.moveSensitivity, 300);
  assert.equal(clean.showMouse, false);
  assert.equal(clean.bpmSync, true);
  assert.equal(clean.editorId, "inp-test-client");
});

test("createInputHub tracks active keys, APM, and desktop isolation warning", () => {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "obs-suite-hub-"));
  const emitted = [];
  try {
    const hub = createInputHub({
      historyDir: tmpDir,
      agentBinaryPath: path.join(tmpDir, "missing.exe"),
      broadcastViewerJson: (obj) => emitted.push(obj),
      autoSpawnAgent: false,
    });

    hub.handleAgentPayload(
      {
        type: "agent_hello",
        pid: 4321,
        winsta: "WinSta0",
        desktop: "exebox-isolated",
        elevated: false,
        registered: true,
        regErr: 0,
      },
      "ws-agent"
    );

    let snap = hub.getStatusSnapshot();
    assert.equal(snap.agentConnected, true);
    assert.ok(snap.desktopWarning.includes("exebox-isolated"));

    hub.handleAgentPayload({ type: "input_event", kind: "key", code: "W", down: true }, "ws-agent");
    hub.handleAgentPayload({ type: "input_event", kind: "key", code: "W", down: true }, "ws-agent");
    hub.handleAgentPayload({ type: "input_event", kind: "mouse", code: "MOUSE1", down: true }, "ws-agent");

    snap = hub.getStatusSnapshot();
    assert.deepEqual(snap.activeCodes.sort(), ["MOUSE1", "W"]);
    assert.equal(snap.apm, 2);

    hub.handleAgentPayload({ type: "input_event", kind: "key", code: "W", down: false }, "ws-agent");
    hub.handleAgentPayload({ type: "clear_all" }, "ws-agent");
    assert.deepEqual(hub.getStatusSnapshot().activeCodes, []);
    hub.stop();
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
});

test("unified overlay server integrates /, /cam, /input, /ws-input, and /api/input-*", async () => {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "obs-suite-srv-"));
  const proc = spawn(process.execPath, [path.join(REPO_ROOT, "overlay", "server.mjs")], {
    cwd: REPO_ROOT,
    env: {
      ...process.env,
      PORT: "0",
      HISTORY_DIR: tmpDir,
      DISABLE_UDP_DISCOVERY: "1",
      AUTO_SPAWN_INPUT_AGENT: "0",
    },
    stdio: ["ignore", "pipe", "pipe"],
  });

  try {
    const port = await new Promise((resolve, reject) => {
      let stdout = "";
      const timer = setTimeout(() => reject(new Error(`Server boot timeout. out=${stdout}`)), 6000);
      proc.stdout.setEncoding("utf8");
      proc.stdout.on("data", (chunk) => {
        stdout += chunk;
        const m = stdout.match(/running on port (\d+)/);
        if (m) {
          clearTimeout(timer);
          resolve(Number(m[1]));
        }
      });
      proc.stderr.on("data", (d) => {
        stdout += d.toString("utf8");
      });
    });

    const base = `http://127.0.0.1:${port}`;
    const [rootRes, camRes, inputRes, healthRes] = await Promise.all([
      fetch(`${base}/`),
      fetch(`${base}/cam`),
      fetch(`${base}/input`),
      fetch(`${base}/api/health`),
    ]);

    assert.equal(rootRes.status, 200);
    assert.equal(camRes.status, 200);
    assert.equal(inputRes.status, 200);
    assert.equal(healthRes.status, 200);

    const rootHtml = await rootRes.text();
    const camHtml = await camRes.text();
    const inputHtml = await inputRes.text();
    const health = await healthRes.json();

    assert.ok(rootHtml.includes('id="input-btn"'));
    assert.ok(rootHtml.includes("msg.type === 'hr'"));
    assert.ok(rootHtml.includes("/ws?role=pulse"));
    assert.ok(rootHtml.includes('wsUrl:"ws://'));
    assert.ok(!rootHtml.includes('/ws",sseUrl'));
    assert.ok(rootHtml.includes('id="ecg-canvas"'));
    assert.ok(rootHtml.includes('Float32Array'));
    assert.ok(rootHtml.includes('backdrop-filter: none !important'));
    assert.ok(camHtml.includes('lastCamRenderKey'));
    assert.ok(camHtml.includes('window.__PULSE_SNAPSHOT__='));
    assert.ok(camHtml.includes('window.__PULSE_STYLE__='));
    assert.ok(camHtml.includes('liveZoneColor'));
    assert.ok(camHtml.includes('scheduleRenderFrame'));
    assert.ok(camHtml.includes('id="cam-live-dot"'));
    assert.ok(!camHtml.includes('<feDropShadow'));
    assert.ok(!camHtml.includes('<animate '));
    assert.ok(inputHtml.includes("window.__INPUT_CONFIG__="));
    assert.ok(inputHtml.includes("window.__PULSE_SNAPSHOT__="));
    assert.ok(inputHtml.includes("window.__PULSE_STYLE__="));
    assert.ok(inputHtml.includes("/ws?role=input"));
    assert.ok(inputHtml.includes("lastBpmThemeKey"));
    assert.ok(inputHtml.includes("resolveHrVisuals"));
    assert.ok(inputHtml.includes("hud-glow-grad"));
    assert.ok(inputHtml.includes(".v-bloom"));
    assert.ok(inputHtml.includes(".is-idle .v-bloom"));
    assert.ok(inputHtml.includes(".v-halo-far"));
    assert.ok(inputHtml.includes("bpm-beating"));
    assert.ok(inputHtml.includes("--press-bg-eff"));
    assert.ok(inputHtml.includes("html.obs-clean"));
    assert.ok(!inputHtml.includes("body.obs-clean html"));
    assert.ok(!inputHtml.includes("color-mix("));
    assert.ok(inputHtml.includes('id="hud-svg"'));
    assert.ok(inputHtml.includes("{ spacerW: W_MOD }"));
    assert.ok(inputHtml.includes("cfg-idle-delay"));
    assert.ok(inputHtml.includes(".v-key.is-idle"));
    assert.ok(inputHtml.includes("--decay-ms"));
    assert.ok(inputHtml.includes(".v-key.is-excited"));
    assert.ok(inputHtml.includes('.m-item[data-code="MOUSE_BODY"].is-excited'));
    assert.ok(inputHtml.includes("--mouse-body-op"));
    assert.ok(inputHtml.includes('id="cfg-mouse-body-op" min="0" max="50"'));
    assert.ok(inputHtml.includes('id="cfg-kbd-scale"'));
    assert.ok(inputHtml.includes('id="cfg-mouse-scale"'));
    assert.ok(inputHtml.includes('id="kbd-group"'));
    assert.ok(inputHtml.includes('id="btn-preview-solid"'));
    assert.ok(inputHtml.includes('#hud-wrap.preview-solid-100'));
    assert.ok(inputHtml.includes("exciteTransient"));
    assert.ok(inputHtml.includes(".v-halo"));
    assert.ok(inputHtml.includes("will-change: opacity"));
    assert.ok(!inputHtml.includes("filter: drop-shadow"));
    const statusJson = await (await fetch(`${base}/api/input-status`)).json();
    assert.equal(typeof statusJson.agentBinaryPath, "string");
    assert.equal(health.ok, true);
    assert.equal(health.port, port);

    const viewer = await connectTestWs(port, "/ws");
    const pulseViewer = await connectTestWs(port, "/ws?role=pulse");
    const agent = await connectTestWs(port, "/ws-input");
    try {
      await viewer.waitFor((m) => m.type === "input_config");
      agent.sendJson({
        type: "agent_hello",
        pid: 8888,
        winsta: "WinSta0",
        desktop: "Default",
        elevated: true,
        registered: true,
        regErr: 0,
      });
      const stMsg = await viewer.waitFor(
        (m) => m.type === "input_status" && m.status?.pid === 8888
      );
      assert.equal(stMsg.status.desktopWarning, "");

      agent.sendJson({ type: "input_event", kind: "key", code: "Q", down: true, ts: Date.now() });
      const evMsg = await viewer.waitFor((m) => m.type === "input_event" && m.code === "Q");
      assert.equal(evMsg.down, true);

      const postCfg = await fetch(`${base}/api/input-config`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ layout: "ow-combat", theme: "val-cyan", slant: 14, editorId: "e2e" }),
      });
      assert.equal(postCfg.status, 200);
      const cfgBroadcast = await viewer.waitFor(
        (m) => m.type === "input_config" && m.config?.layout === "ow-combat"
      );
      assert.equal(cfgBroadcast.config.slant, 14);
      assert.equal(cfgBroadcast.config.editorId, "e2e");

      const persisted = JSON.parse(fs.readFileSync(path.join(tmpDir, "input-config.json"), "utf8"));
      assert.equal(persisted.layout, "ow-combat");

      const initStyle = await (await fetch(`${base}/api/style`)).json();
      assert.equal(initStyle.midBpm, 92);
      assert.equal(initStyle.highBpm, 105);

      const postStyle = await (
        await fetch(`${base}/api/style`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ midBpm: 90, highBpm: 91 }),
        })
      ).json();
      assert.equal(postStyle.midBpm, 90);
      assert.equal(postStyle.highBpm, 95);

      const styleBroadcast = await viewer.waitFor(
        (m) => m.type === "style" && m.style?.midBpm === 90
      );
      assert.equal(styleBroadcast.style.highBpm, 95);

      await fetch(`${base}/api/push`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ bpm: 100, connected: true, stale: false }),
      });
      const hist = await (await fetch(`${base}/api/history?range=all`)).json();
      assert.equal(hist.summary.highPct, 100);
      await pulseViewer.waitFor((m) => m.bpm === 100 && m.stale === false);
      const pulseSeenTypes = pulseViewer.messages.map((m) => m && m.type).filter(Boolean);
      assert.ok(pulseSeenTypes.includes("style"));
      assert.ok(
        !pulseSeenTypes.some((t) => t.startsWith("input_") || t === "cam_config"),
        `pulse viewer should ignore input/cam frames, saw: ${pulseSeenTypes.join(",")}`
      );
    } finally {
      agent.close();
      pulseViewer.close();
      viewer.close();
    }
  } finally {
    if (proc.exitCode === null && proc.signalCode === null) {
      proc.kill();
      await new Promise((resolve) => {
        const timer = setTimeout(resolve, 2000);
        proc.once("exit", () => {
          clearTimeout(timer);
          resolve();
        });
      });
    }
    fs.rmSync(tmpDir, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
  }
});

test("server exits gracefully (code 0) on EADDRINUSE without crash loop", async () => {
  const occupied = net.createServer();
  await new Promise((resolve) => occupied.listen(0, "0.0.0.0", resolve));
  const { port } = occupied.address();
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "oss-eaddrinuse-"));

  try {
    const proc = spawn(process.execPath, [path.join(REPO_ROOT, "overlay", "server.mjs")], {
      cwd: REPO_ROOT,
      env: {
        ...process.env,
        PORT: String(port),
        DISABLE_UDP_DISCOVERY: "1",
        AUTO_SPAWN_INPUT_AGENT: "0",
        HISTORY_DIR: tmpDir,
      },
      stdio: ["ignore", "pipe", "pipe"],
    });

    let stderr = "";
    proc.stderr.setEncoding("utf8");
    proc.stderr.on("data", (chunk) => {
      stderr += chunk;
    });

    const exitCode = await new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        proc.kill();
        reject(new Error("duplicate server did not exit on EADDRINUSE"));
      }, 5000);
      proc.once("exit", (code) => {
        clearTimeout(timer);
        resolve(code);
      });
    });

    assert.equal(exitCode, 0);
    assert.match(stderr, /EADDRINUSE|already in use/i);
  } finally {
    await new Promise((resolve) => occupied.close(() => resolve()));
    fs.rmSync(tmpDir, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
  }
});
