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
import {
  classifyObsBrowserUrl,
  computeWidgetObsSize,
} from "../overlay/lib/obs-sync.mjs";
import { createWsReader, encodeWsFrame, encodeWsText } from "../overlay/lib/ws-codec.mjs";
import {
  DEFAULT_GEAR_CONFIG,
  DEFAULT_STAGE_CONFIG,
  MAX_STAGE_PRESETS,
  sanitizeCamConfig,
  sanitizeCamSlot,
  sanitizeGearConfig,
  sanitizeStageConfig,
  sanitizeStagePresetStore,
} from "../overlay/lib/suite-configs.mjs";

const REPO_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

function spawnSuiteServer(opts) {
  const rustBin = process.env.OBS_SUITE_SERVER_BIN;
  if (rustBin && fs.existsSync(rustBin)) {
    return spawn(rustBin, [], opts);
  }
  return spawn(process.execPath, [path.join(REPO_ROOT, "overlay", "server.mjs")], opts);
}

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
  assert.equal(DEFAULT_INPUT_CONFIG.obsFit, false);
  const scaleObsClean = sanitizeInputConfig({ scale: 10, obsFit: true }, DEFAULT_INPUT_CONFIG);
  assert.equal(scaleObsClean.scale, 20);
  assert.equal(scaleObsClean.obsFit, true);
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
  const proc = spawnSuiteServer({
    cwd: REPO_ROOT,
    env: {
      ...process.env,
      PORT: "0",
      HISTORY_DIR: tmpDir,
      DISABLE_UDP_DISCOVERY: "1",
      AUTO_SPAWN_INPUT_AGENT: "0",
      DISABLE_NATIVE_OVERLAY: "1",
      DISABLE_OBS_SYNC: "1",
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
    const [rootRes, camRes, camHandRes, inputRes, inputKbdRes, inputMouseRes, gearRes, stageRes, stageObsRes, assetRes, sharedTokensRes, sharedCoreRes, sharedWidgetsRes, sharedCssRes, sharedHistoryRes, healthRes] = await Promise.all([
      fetch(`${base}/`),
      fetch(`${base}/cam`),
      fetch(`${base}/cam?slot=hand`),
      fetch(`${base}/input`),
      fetch(`${base}/input?part=kbd`),
      fetch(`${base}/input?part=mouse`),
      fetch(`${base}/gear`),
      fetch(`${base}/stage`),
      fetch(`${base}/stage?obs=1`),
      fetch(`${base}/assets/clove_low.png`),
      fetch(`${base}/shared/design-tokens.js`),
      fetch(`${base}/shared/core.js`),
      fetch(`${base}/shared/widgets.js`),
      fetch(`${base}/shared/studio.css`),
      fetch(`${base}/shared/pulse-history.js`),
      fetch(`${base}/api/health`),
    ]);

    assert.equal(rootRes.status, 200);
    assert.equal(camRes.status, 200);
    assert.equal(camHandRes.status, 200);
    assert.equal(inputRes.status, 200);
    assert.equal(inputKbdRes.status, 200);
    assert.equal(inputMouseRes.status, 200);
    assert.equal(gearRes.status, 200);
    assert.equal(stageRes.status, 200);
    assert.equal(stageObsRes.status, 200);
    assert.equal(assetRes.status, 200);
    assert.equal(assetRes.headers.get("content-type"), "image/png");
    assert.equal(sharedTokensRes.status, 200);
    assert.match(sharedTokensRes.headers.get("content-type") || "", /javascript/);
    assert.equal(sharedCoreRes.status, 200);
    assert.match(sharedCoreRes.headers.get("content-type") || "", /javascript/);
    assert.equal(sharedWidgetsRes.status, 200);
    assert.match(sharedWidgetsRes.headers.get("content-type") || "", /javascript/);
    assert.equal(sharedCssRes.status, 200);
    assert.match(sharedCssRes.headers.get("content-type") || "", /css/);
    assert.equal(sharedHistoryRes.status, 200);
    assert.match(sharedHistoryRes.headers.get("content-type") || "", /javascript/);
    assert.equal(healthRes.status, 200);

    const rootHtml = await rootRes.text();
    const camHtml = await camRes.text();
    const camHandHtml = await camHandRes.text();
    const inputHtml = await inputRes.text();
    const gearHtml = await gearRes.text();
    const stageHtml = await stageRes.text();
    const stageObsHtml = await stageObsRes.text();
    const designTokensJs = await sharedTokensRes.text();
    const coreJs = await sharedCoreRes.text();
    const widgetsJs = await sharedWidgetsRes.text();
    const studioCss = await sharedCssRes.text();
    const pulseHistoryJs = await sharedHistoryRes.text();
    const health = await healthRes.json();

    const sharedBundle = designTokensJs + "\n" + coreJs + "\n" + widgetsJs + "\n" + studioCss + "\n" + pulseHistoryJs;
    for (const src of [rootHtml, camHtml, inputHtml, gearHtml, stageHtml, sharedBundle]) {
      assert.ok(!src.includes("color-mix("));
      assert.ok(!src.includes("<animate "));
      assert.ok(!src.includes("<feDropShadow"));
    }
    assert.ok(!inputHtml.includes("filter: drop-shadow"));
    assert.ok(!studioCss.includes("filter: drop-shadow"));
    assert.ok(!stageHtml.includes("filter: drop-shadow"));

    assert.ok(camHandHtml.includes('window.__CAM_SLOT__="hand"'));
    assert.ok(gearHtml.includes('window.__GEAR_CONFIG__='));
    assert.ok(stageHtml.includes('window.__STAGE_CONFIG__='));
    assert.ok(stageObsHtml.includes('window.__STAGE_CONFIG__='));
    assert.ok(stageObsHtml.includes('obs-clean'));
    assert.ok(stageHtml.includes('id="stage-canvas-1920"'));
    assert.ok(stageHtml.includes('input-kbd'));
    assert.ok(stageHtml.includes('input-mouse'));
    assert.ok(stageHtml.includes('.resize-h'));
    assert.ok(stageHtml.includes('data-dir="se"'));
    assert.ok(stageHtml.includes('data-act="cam-w"'));
    assert.ok(stageHtml.includes('data-act="cam-h"'));
    assert.ok(stageHtml.includes('data-act="wid-w"'));
    assert.ok(stageHtml.includes('data-act="bpm-sync"'));
    assert.ok(stageHtml.includes('id="btn-create-desktop-shortcut"'));
    assert.equal(typeof health.nativeOverlay, "object");

    assert.ok(rootHtml.includes('id="input-btn"'));
    assert.ok(rootHtml.includes("msg.type === 'hr'"));
    assert.ok(rootHtml.includes("/ws?role=pulse"));
    assert.ok(rootHtml.includes('wsUrl:"ws://'));
    assert.ok(!rootHtml.includes('/ws",sseUrl'));
    assert.ok(rootHtml.includes('id="ecg-canvas"'));
    assert.ok(rootHtml.includes('Float32Array'));
    assert.ok(rootHtml.includes('backdrop-filter: none !important'));
    assert.ok(!rootHtml.includes('-webkit-text-fill-color: transparent'));
    assert.ok(!rootHtml.includes("Math.min(baseU, fitMaxU)"));
    assert.ok(rootHtml.includes("widgetEl.getBoundingClientRect()"));
    assert.ok(!camHtml.includes("Math.min(1, vw /"));
    assert.ok(inputHtml.includes("fitScale"));
    assert.ok(inputHtml.includes("cfg-obs-fit"));
    assert.ok(inputHtml.includes("Math.min(out.scaleFactor, fitScale)"));
    assert.ok(inputHtml.includes("window.addEventListener('resize'"));
    assert.ok(gearHtml.includes("fitScale"));
    assert.ok(gearHtml.includes("cfg-obs-fit"));
    assert.ok(gearHtml.includes("Math.min(userScale, fitScale)"));
    assert.ok(gearHtml.includes("window.addEventListener('resize'"));
    assert.ok(camHtml.includes('lastCamRenderKey'));
    assert.ok(camHtml.includes('window.__PULSE_SNAPSHOT__='));
    assert.ok(camHtml.includes('window.__PULSE_STYLE__='));
    assert.ok(camHtml.includes('liveZoneColor'));
    assert.ok(camHtml.includes('scheduleRenderFrame'));
    assert.ok(camHtml.includes('id="cam-live-dot"'));

    const inputBundle = inputHtml + "\n" + studioCss + "\n" + widgetsJs + "\n" + designTokensJs;
    assert.ok(inputHtml.includes("window.__INPUT_CONFIG__="));
    assert.ok(inputHtml.includes("window.__PULSE_SNAPSHOT__="));
    assert.ok(inputHtml.includes("window.__PULSE_STYLE__="));
    assert.ok(inputHtml.includes("/ws?role=input"));
    assert.ok(inputHtml.includes("lastBpmThemeKey"));
    assert.ok(inputHtml.includes("resolveHrVisuals"));
    assert.ok(inputHtml.includes("html.obs-clean"));
    assert.ok(!inputHtml.includes("body.obs-clean html"));
    assert.ok(inputHtml.includes('id="hud-svg"'));
    assert.ok(inputHtml.includes("cfg-idle-delay"));
    assert.ok(inputHtml.includes('id="cfg-mouse-body-op" min="0" max="50"'));
    assert.ok(inputHtml.includes('id="cfg-kbd-scale"'));
    assert.ok(inputHtml.includes('id="cfg-mouse-scale"'));
    assert.ok(inputHtml.includes('id="btn-preview-solid"'));
    assert.ok(inputHtml.includes("exciteTransient"));
    assert.ok(inputBundle.includes("hud-glow-grad"));
    assert.ok(inputBundle.includes(".v-bloom"));
    assert.ok(inputBundle.includes(".is-idle .v-bloom"));
    assert.ok(inputBundle.includes(".v-halo-far"));
    assert.ok(inputBundle.includes("bpm-beating"));
    assert.ok(inputBundle.includes("--press-bg-eff"));
    assert.ok(inputBundle.includes('"spacerW": 60'));
    assert.ok(inputBundle.includes(".v-key.is-idle"));
    assert.ok(inputBundle.includes("--decay-ms"));
    assert.ok(inputBundle.includes(".v-key.is-excited"));
    assert.ok(inputBundle.includes('.m-item[data-code="MOUSE_BODY"].is-excited'));
    assert.ok(inputBundle.includes("--mouse-body-op"));
    assert.ok(inputBundle.includes('id="kbd-group"'));
    assert.ok(inputBundle.includes("#hud-wrap.preview-solid-100"));
    assert.ok(inputBundle.includes(".v-halo"));
    assert.ok(inputBundle.includes("will-change: opacity"));
    const statusJson = await (await fetch(`${base}/api/input-status`)).json();
    assert.equal(typeof statusJson.agentBinaryPath, "string");
    assert.equal(health.ok, true);
    assert.equal(health.port, port);

    const viewer = await connectTestWs(port, "/ws");
    const stageViewer = await connectTestWs(port, "/ws?role=stage");
    const pulseViewer = await connectTestWs(port, "/ws?role=pulse");
    const agent = await connectTestWs(port, "/ws-input");
    try {
      await viewer.waitFor((m) => m.type === "input_config");
      await stageViewer.waitFor((m) => m.type === "stage_config");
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
      // Test handcam slot isolation, gear carousel defaults, and stage drag persistence
      const gearInit = await (await fetch(`${base}/api/gear-config`)).json();
      assert.equal(gearInit.games[0].dpi, 800);
      assert.equal(gearInit.games[0].sens, 0.3);
      assert.equal(gearInit.peripherals.mouse, "毒蝰 Mini 有线");
      assert.equal(gearInit.peripherals.keyboard, "醉鹿 G60");
      assert.equal(gearInit.peripherals.mousepad, "国产剑匠零 20r");

      const handRes = await fetch(`${base}/api/cam-config?slot=hand`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ slot: "hand", tag: "MOUSE CAM", badgePos: "br", inputPulse: true, w: 400, h: 300 }),
      });
      assert.equal(handRes.status, 200);
      const handBroadcast = await viewer.waitFor(
        (m) => m.type === "cam_config" && m.slot === "hand" && m.config?.badgePos === "br"
      );
      assert.equal(handBroadcast.config.tag, "MOUSE CAM");
      assert.ok(fs.existsSync(path.join(tmpDir, "cam-config-hand.json")));
      const mainStillIntact = await (await fetch(`${base}/api/cam-config?slot=main`)).json();
      assert.equal(mainStillIntact.tag, "GAMING LIVE");

      const gearPost = await (await fetch(`${base}/api/gear-config`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ stats: { wins: 3, losses: 1 }, intervalSec: 6 }),
      })).json();
      assert.equal(gearPost.stats.wins, 3);
      await viewer.waitFor((m) => m.type === "gear_config" && m.config?.stats?.wins === 3);

      const stagePost = await (await fetch(`${base}/api/stage-config`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ widgets: { gear: { x: 1420, y: 80 } } }),
      })).json();
      assert.equal(stagePost.widgets.gear.x, 1420);
      await stageViewer.waitFor((m) => m.type === "stage_config" && m.config?.widgets?.gear?.x === 1420);

      // Verify OBS vs Companion profile isolation on WS + HTTP + shared live input events
      await fetch(`${base}/api/style?profile=companion`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ fontSize: 108, theme: "cyber" }),
      });
      await stageViewer.waitFor((m) => m.type === "style" && m.profile === "companion" && m.style?.fontSize === 108);
      const obsStyleAfter = await (await fetch(`${base}/api/style?profile=obs`)).json();
      assert.notEqual(obsStyleAfter.fontSize, 108, "Companion style edit must NOT overwrite OBS style");
      assert.ok(!pulseViewer.messages.some((m) => m.type === "style" && m.style?.fontSize === 108), "OBS pulse WS must NOT receive companion style");

      // Both OBS and Companion still receive live hardware input_event
      agent.sendJson({ type: "input_event", kind: "key", code: "Q", down: true, ts: Date.now() });
      await stageViewer.waitFor((m) => m.type === "input_event" && m.code === "Q" && m.down === true);

      // Sync OBS -> Companion on demand without coupling future edits
      const syncRes = await (await fetch(`${base}/api/sync-profile`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ from: "obs", to: "companion" }),
      })).json();
      assert.equal(syncRes.ok, true);
      const compAfterSync = await (await fetch(`${base}/api/gear-config?profile=companion`)).json();
      assert.equal(compAfterSync.stats.wins, 3);
      await fetch(`${base}/api/gear-config?profile=obs`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ width: 510 }),
      });
      const compWidthLater = await (await fetch(`${base}/api/gear-config?profile=companion`)).json();
      assert.notEqual(compWidthLater.width, 510, "Edits after /api/sync-profile remain independent");

      const pulseSeenTypes = pulseViewer.messages.map((m) => m && m.type).filter(Boolean);
      assert.ok(pulseSeenTypes.includes("style"));
      assert.ok(
        !pulseSeenTypes.some(
          (t) =>
            t.startsWith("input_") ||
            t === "cam_config" ||
            t === "gear_config" ||
            t === "stage_config" ||
            t === "native_overlay_status"
        ),
        `pulse viewer should ignore input/cam/gear/stage frames, saw: ${pulseSeenTypes.join(",")}`
      );
    } finally {
      agent.close();
      pulseViewer.close();
      stageViewer.close();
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

test("sanitizeGearConfig, sanitizeCamSlot, and sanitizeStageConfig enforce bounds", () => {
  assert.equal(sanitizeCamSlot("../bad"), "main");
  assert.equal(sanitizeCamSlot("HAND"), "hand");

  const cam = sanitizeCamConfig({ badgePos: "tr", inputPulse: true, thick: 4.5 }, undefined);
  assert.equal(cam.badgePos, "tr");
  assert.equal(cam.inputPulse, true);

  const gear = sanitizeGearConfig(
    { displayMode: "bare", intervalSec: 1, opacity: 5, width: 999, scale: 10, obsFit: true, games: [{ id: "g1", name: "Test", dpi: 999999, sens: 0 }] },
    DEFAULT_GEAR_CONFIG
  );
  assert.equal(DEFAULT_GEAR_CONFIG.displayMode, "ticker");
  assert.equal(DEFAULT_GEAR_CONFIG.obsFit, false);
  assert.equal(gear.displayMode, "bare");
  assert.equal(gear.intervalSec, 2);
  assert.equal(gear.opacity, 20);
  assert.equal(gear.width, 560);
  assert.equal(gear.scale, 25);
  assert.equal(gear.obsFit, true);
  assert.equal(gear.games[0].dpi, 32000);
  assert.equal(gear.games[0].sens, 0.01);

  const stage = sanitizeStageConfig(
    { widgets: { "input-kbd": { x: 9999, scaleX: 9, scaleY: 0.1 }, "cam-main": { x: -240 } } },
    DEFAULT_STAGE_CONFIG
  );
  assert.equal(stage.widgets["input-kbd"].x, 1920 - 24);
  assert.equal(stage.widgets["input-kbd"].scaleX, 3);
  assert.equal(stage.widgets["input-kbd"].scaleY, 0.25);
  assert.equal(stage.widgets["cam-main"].x, -120);

  const migrated = sanitizeStageConfig({ widgets: { input: { x: 500, y: 720, scale: 1.2 } } }, DEFAULT_STAGE_CONFIG);
  assert.equal(migrated.widgets["input-kbd"].x, 500);
  assert.equal(migrated.widgets["input-kbd"].y, 720);
  assert.equal(migrated.widgets["input-kbd"].scaleX, 1.2);
  assert.equal(migrated.widgets["input-mouse"].x, 780);
  assert.equal(migrated.widgets.input, undefined);
});

test("server loads persisted cam-config.json on startup", async () => {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "oss-cam-persist-"));
  fs.writeFileSync(
    path.join(tmpDir, "cam-config.json"),
    JSON.stringify({ w: 812, h: 456, tag: "PERSISTED", corner: "round" }),
    "utf8"
  );
  const proc = spawnSuiteServer({
    cwd: REPO_ROOT,
    env: {
      ...process.env,
      PORT: "0",
      HISTORY_DIR: tmpDir,
      DISABLE_UDP_DISCOVERY: "1",
      AUTO_SPAWN_INPUT_AGENT: "0",
      DISABLE_NATIVE_OVERLAY: "1",
      DISABLE_OBS_SYNC: "1",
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
    });

    const camMain = await (await fetch(`http://127.0.0.1:${port}/api/cam-config?slot=main`)).json();
    assert.equal(camMain.w, 812);
    assert.equal(camMain.h, 456);
    assert.equal(camMain.tag, "PERSISTED");
    assert.equal(camMain.corner, "round");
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
    const proc = spawnSuiteServer({
      cwd: REPO_ROOT,
      env: {
        ...process.env,
        PORT: String(port),
        DISABLE_UDP_DISCOVERY: "1",
        AUTO_SPAWN_INPUT_AGENT: "0",
        HISTORY_DIR: tmpDir,
        DISABLE_OBS_SYNC: "1",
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

test("sanitizeStagePresetStore validates IDs, deduplicates, caps max, and validates snapshots", () => {
  const many = Array.from({ length: MAX_STAGE_PRESETS + 5 }, (_, i) => ({
    id: i === 1 ? "p0" : `p${i}`,
    name: `方案 ${i}   `,
    snapshot: { camMain: { thick: 14, c1: "#112233" } },
  }));
  many.unshift({ id: "INVALID ID!", name: "bad" });

  const clean = sanitizeStagePresetStore(
    { activePresetId: "missing-id", presets: many },
    { cam: (slot, raw) => (raw ? sanitizeCamConfig(raw) : null) }
  );
  assert.equal(clean.version, 1);
  assert.equal(clean.activePresetId, "");
  assert.equal(clean.presets.length, MAX_STAGE_PRESETS);
  assert.equal(clean.presets[0].id, "p0");
  assert.equal(clean.presets[0].snapshot.camMain.thick, 14);
});

test("stage-presets save, apply, rename, delete persist across server restart", async () => {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "oss-presets-"));

  async function bootServer() {
    const proc = spawnSuiteServer({
      cwd: REPO_ROOT,
      env: {
        ...process.env,
        PORT: "0",
        HISTORY_DIR: tmpDir,
        DISABLE_UDP_DISCOVERY: "1",
        AUTO_SPAWN_INPUT_AGENT: "0",
        DISABLE_NATIVE_OVERLAY: "1",
        DISABLE_OBS_SYNC: "1",
      },
      stdio: ["ignore", "pipe", "pipe"],
    });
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
    });
    return { proc, port };
  }

  async function killServer(proc) {
    if (proc && proc.exitCode === null && proc.signalCode === null) {
      proc.kill();
      await new Promise((resolve) => {
        const timer = setTimeout(resolve, 2000);
        proc.once("exit", () => {
          clearTimeout(timer);
          resolve();
        });
      });
    }
  }

  let s1 = null;
  let s2 = null;
  try {
    s1 = await bootServer();
    const base1 = `http://127.0.0.1:${s1.port}`;
    const postJson = async (url, obj) => {
      const res = await fetch(url, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(obj),
      });
      return { status: res.status, data: await res.json() };
    };

    await postJson(`${base1}/api/cam-config?slot=main&profile=obs`, { thick: 5, corner: "chamfer", c1: "#ff0033" });
    await postJson(`${base1}/api/cam-config?slot=main&profile=companion`, { thick: 12, corner: "round", c1: "#22d3ee" });
    await postJson(`${base1}/api/input-config?profile=companion`, { borderWidth: 3.5, slant: 6, layout: "ow-combat" });
    await postJson(`${base1}/api/gear-config?profile=companion`, { width: 420, displayMode: "card" });
    await postJson(`${base1}/api/style?profile=companion`, { fontSize: 82, theme: "cyber" });
    await postJson(`${base1}/api/stage-config`, {
      widgets: { ...DEFAULT_STAGE_CONFIG.widgets, "input-kbd": { enabled: true, x: 222, y: 711, scale: 1.25 } },
    });

    const saveRes = await postJson(`${base1}/api/stage-presets/save`, { name: "Valorant 比赛预设" });
    assert.equal(saveRes.status, 200);
    assert.equal(saveRes.data.ok, true);
    const pid = saveRes.data.preset.id;
    assert.equal(saveRes.data.activePresetId, pid);

    await postJson(`${base1}/api/cam-config?slot=main&profile=companion`, { thick: 3, corner: "sharp", c1: "#ffffff" });
    await postJson(`${base1}/api/input-config?profile=companion`, { borderWidth: 1, slant: 0, layout: "ultra-slim" });
    await postJson(`${base1}/api/gear-config?profile=companion`, { width: 260, displayMode: "bare" });
    await postJson(`${base1}/api/style?profile=companion`, { fontSize: 48, theme: "neon" });
    await postJson(`${base1}/api/stage-config`, {
      widgets: { ...DEFAULT_STAGE_CONFIG.widgets, "input-kbd": { enabled: true, x: 999, y: 111, scale: 0.7 } },
    });

    const applyRes = await postJson(`${base1}/api/stage-presets/apply`, { id: pid });
    assert.equal(applyRes.status, 200);
    assert.equal(applyRes.data.ok, true);
    const obsCamStillIntact = await (await fetch(`${base1}/api/cam-config?slot=main&profile=obs`)).json();
    assert.equal(obsCamStillIntact.thick, 5, "Applying companion preset must not touch OBS cam");
    assert.equal(applyRes.data.applied.camMain.thick, 12);
    assert.equal(applyRes.data.applied.camMain.corner, "round");
    assert.equal(applyRes.data.applied.camMain.c1, "#22d3ee");
    assert.equal(applyRes.data.applied.input.borderWidth, 3.5);
    assert.equal(applyRes.data.applied.input.layout, "ow-combat");
    assert.equal(applyRes.data.applied.gear.width, 420);
    assert.equal(applyRes.data.applied.gear.displayMode, "card");
    assert.equal(applyRes.data.applied.style.fontSize, 82);
    assert.equal(applyRes.data.applied.style.theme, "cyber");
    assert.equal(applyRes.data.applied.stage.widgets["input-kbd"].x, 222);
    assert.equal(applyRes.data.applied.stage.widgets["input-kbd"].scale, 1.25);

    const renRes = await postJson(`${base1}/api/stage-presets/rename`, { id: pid, name: "瓦罗兰特主方案" });
    assert.equal(renRes.status, 200);
    assert.equal(renRes.data.preset.name, "瓦罗兰特主方案");

    await killServer(s1.proc);
    s1 = null;

    s2 = await bootServer();
    const base2 = `http://127.0.0.1:${s2.port}`;
    const listRes = await (await fetch(`${base2}/api/stage-presets`)).json();
    assert.equal(listRes.ok, true);
    assert.equal(listRes.activePresetId, pid);
    assert.equal(listRes.presets.length, 1);
    assert.equal(listRes.presets[0].name, "瓦罗兰特主方案");
    assert.equal(listRes.presets[0].snapshot.camMain.thick, 12);

    const stageHtml = await (await fetch(`${base2}/stage`)).text();
    assert.ok(stageHtml.includes("window.__STAGE_PRESETS__="));
    assert.ok(stageHtml.includes('id="preset-list"'));

    for (const route of ["/", "/cam", "/gear", "/input", "/stage"]) {
      const pageRes = await fetch(`${base2}${route}`);
      assert.equal(pageRes.status, 200, `Expected 200 for ${route}`);
      const pageBody = await pageRes.text();
      assert.ok(pageBody.includes('rel="icon"'), `Expected favicon link in ${route}`);
    }
    const svgRes = await fetch(`${base2}/assets/logo-stage.svg`);
    assert.equal(svgRes.status, 200);
    assert.ok((svgRes.headers.get("content-type") || "").includes("image/svg+xml"));
    const favSvgRes = await fetch(`${base2}/favicon.svg`);
    assert.equal(favSvgRes.status, 200);
    assert.ok((favSvgRes.headers.get("content-type") || "").includes("image/svg+xml"));
    const favIcoRes = await fetch(`${base2}/favicon.ico`);
    assert.equal(favIcoRes.status, 200);
    assert.ok((favIcoRes.headers.get("content-type") || "").includes("image/x-icon"));

    const delRes = await postJson(`${base2}/api/stage-presets/delete`, { id: pid });
    assert.equal(delRes.status, 200);
    assert.equal(delRes.data.presets.length, 0);
    assert.equal(delRes.data.activePresetId, "");
  } finally {
    await killServer(s1?.proc);
    await killServer(s2?.proc);
    fs.rmSync(tmpDir, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
  }
});

test("classifyObsBrowserUrl and computeWidgetObsSize match OBS suite sources accurately", () => {
  assert.deepEqual(classifyObsBrowserUrl("http://127.0.0.1:3030/input?obs=1", 3030), { widget: "input", part: "all" });
  assert.deepEqual(classifyObsBrowserUrl("http://192.168.1.50:3030/input?part=kbd&obs=1", 3030), { widget: "input", part: "kbd" });
  assert.deepEqual(classifyObsBrowserUrl("http://localhost:3030/?obs=1", 3030), { widget: "pulse", part: "all" });
  assert.deepEqual(classifyObsBrowserUrl("http://127.0.0.1:3030/cam?slot=hand&obs=1", 3030), { widget: "cam-hand", part: "all" });
  assert.deepEqual(classifyObsBrowserUrl("http://127.0.0.1:3030/gear?obs=1", 3030), { widget: "gear", part: "all" });
  assert.equal(classifyObsBrowserUrl("https://example.com/alerts?token=123", 3030), null);
  assert.equal(classifyObsBrowserUrl("http://127.0.0.1:9999/input?obs=1", 3030), null);

  const inpSize = computeWidgetObsSize("input", { getInput: () => ({ ...DEFAULT_INPUT_CONFIG, scale: 85, slant: 11, mouseGap: 160 }) });
  assert.ok(inpSize.width >= 400 && inpSize.width <= 460);
  assert.ok(inpSize.height >= 140 && inpSize.height <= 180);

  const pulseSize = computeWidgetObsSize("pulse", { getStyle: () => ({ fontSize: 68, scale: 100, bgAlpha: -1, showHeart: true, showEcg: true, showUnit: true }) });
  assert.ok(pulseSize.width >= 500 && pulseSize.width <= 600);
  assert.equal(computeWidgetObsSize("cam-main", { getCam: () => ({ w: 640, h: 360, obsFit: "fill" }) }), null);
  assert.deepEqual(computeWidgetObsSize("cam-main", { getCam: () => ({ w: 520, h: 390, obsFit: "ratio" }) }), { width: 520, height: 390 });
});

test("obs-sync connects to OBS WebSocket v5, syncs sizes, resets transforms, and ignores companion edits", async () => {
  const { default: http } = await import("node:http");
  const password = "secret-obs-pwd";
  const salt = "mock-salt-123";
  const challenge = "mock-challenge-456";
  const expectedAuth = crypto
    .createHash("sha256")
    .update(
      crypto.createHash("sha256").update(password + salt, "utf8").digest("base64") + challenge,
      "utf8"
    )
    .digest("base64");

  const mockSources = new Map([
    ["键鼠源", { kind: "browser_source", settings: { url: "", width: 800, height: 600 } }],
    ["心率源", { kind: "browser_source", settings: { url: "", width: 800, height: 600 } }],
    ["主摄源", { kind: "browser_source", settings: { url: "", width: 800, height: 600 } }],
    ["外设源", { kind: "browser_source", settings: { url: "", width: 800, height: 600 } }],
    ["第三方源", { kind: "browser_source", settings: { url: "https://example.com/alerts", width: 800, height: 600 } }],
  ]);
  const setCalls = [];
  const transformCalls = [];

  const mockObs = http.createServer();
  const mockSockets = new Set();
  mockObs.on("upgrade", (req, socket) => {
    const accept = crypto
      .createHash("sha1")
      .update(req.headers["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")
      .digest("base64");
    socket.write(
      `HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`
    );
    mockSockets.add(socket);
    socket.write(
      encodeWsText(
        JSON.stringify({
          op: 0,
          d: { obsWebSocketVersion: "5.5.4", rpcVersion: 1, authentication: { challenge, salt } },
        })
      )
    );
    const reader = createWsReader(
      (text) => {
        const msg = JSON.parse(text);
        if (msg.op === 1) {
          if (msg.d?.authentication !== expectedAuth) {
            const closePayload = Buffer.allocUnsafe(2);
            closePayload.writeUInt16BE(4009, 0);
            socket.write(encodeWsFrame(0x8, closePayload));
            socket.end();
            return;
          }
          socket.write(encodeWsText(JSON.stringify({ op: 2, d: { negotiatedRpcVersion: 1 } })));
        } else if (msg.op === 6) {
          const { requestType, requestId, requestData = {} } = msg.d;
          let responseData = {};
          if (requestType === "GetVersion") {
            responseData = { obsVersion: "33.0.1", obsWebSocketVersion: "5.5.4" };
          } else if (requestType === "GetInputList") {
            responseData = {
              inputs: Array.from(mockSources.entries()).map(([inputName, v]) => ({
                inputName,
                inputKind: v.kind,
              })),
            };
          } else if (requestType === "GetInputSettings") {
            responseData = { inputSettings: { ...mockSources.get(requestData.inputName).settings } };
          } else if (requestType === "SetInputSettings") {
            const entry = mockSources.get(requestData.inputName);
            Object.assign(entry.settings, requestData.inputSettings);
            setCalls.push({ inputName: requestData.inputName, ...requestData });
          } else if (requestType === "GetSceneList") {
            responseData = { scenes: [{ sceneName: "主场景" }] };
          } else if (requestType === "GetSceneItemList") {
            responseData = {
              sceneItems: [
                { sceneItemId: 11, sourceName: "键鼠源" },
                { sceneItemId: 22, sourceName: "第三方源" },
              ],
            };
          } else if (requestType === "SetSceneItemTransform") {
            transformCalls.push(requestData);
          }
          socket.write(
            encodeWsText(
              JSON.stringify({
                op: 7,
                d: { requestType, requestId, requestStatus: { result: true, code: 100 }, responseData },
              })
            )
          );
        }
      },
      () => mockSockets.delete(socket)
    );
    socket.on("data", (c) => reader.push(c, socket));
    socket.on("close", () => mockSockets.delete(socket));
    socket.on("error", () => mockSockets.delete(socket));
  });

  await new Promise((resolve) => mockObs.listen(0, "127.0.0.1", resolve));
  const obsPort = mockObs.address().port;
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "obs-suite-obssync-"));
  let srvProc = null;

  try {
    srvProc = spawnSuiteServer({
      cwd: REPO_ROOT,
      env: {
        ...process.env,
        PORT: "0",
        HISTORY_DIR: tmpDir,
        DISABLE_UDP_DISCOVERY: "1",
        AUTO_SPAWN_INPUT_AGENT: "0",
        DISABLE_NATIVE_OVERLAY: "1",
      },
      stdio: ["ignore", "pipe", "pipe"],
    });
    const srvPort = await new Promise((resolve, reject) => {
      let stdout = "";
      const timer = setTimeout(() => reject(new Error(`Server boot timeout. out=${stdout}`)), 6000);
      srvProc.stdout.setEncoding("utf8");
      srvProc.stdout.on("data", (chunk) => {
        stdout += chunk;
        const m = stdout.match(/running on port (\d+)/);
        if (m) {
          clearTimeout(timer);
          resolve(Number(m[1]));
        }
      });
    });

    mockSources.get("键鼠源").settings.url = `http://127.0.0.1:${srvPort}/input?obs=1`;
    mockSources.get("心率源").settings.url = `http://127.0.0.1:${srvPort}/?obs=1`;
    mockSources.get("主摄源").settings.url = `http://127.0.0.1:${srvPort}/cam?obs=1`;
    mockSources.get("外设源").settings.url = `http://127.0.0.1:${srvPort}/gear?obs=1`;

    const base = `http://127.0.0.1:${srvPort}`;
    const uiRes = await fetch(`${base}/shared/obs-sync-ui.js`);
    assert.equal(uiRes.status, 200);
    const uiJs = await uiRes.text();
    for (const banned of ["color-mix(", "<animate ", "<feDropShadow", "filter: drop-shadow"]) {
      assert.ok(!uiJs.includes(banned), `Unexpected banned pattern ${banned} in obs-sync-ui.js`);
    }

    const badAuth = await (
      await fetch(`${base}/api/obs-sync/config`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ enabled: true, host: "127.0.0.1", port: obsPort, password: "wrong", autoSync: true }),
      })
    ).json();
    assert.equal(badAuth.ok, false);
    assert.match(badAuth.error, /密码|认证/);

    const goodAuth = await (
      await fetch(`${base}/api/obs-sync/config`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ enabled: true, host: "127.0.0.1", port: obsPort, password, autoSync: true }),
      })
    ).json();
    assert.equal(goodAuth.ok, true);
    assert.equal(goodAuth.status.connected, true);
    assert.equal(goodAuth.status.hasPassword, true);
    assert.equal(goodAuth.status.password, undefined, "Raw password must never be exposed");
    assert.equal(goodAuth.status.matchedSources.length, 4, "Should skip external alert URL");
    assert.equal(mockSources.get("第三方源").settings.width, 800);
    assert.notEqual(mockSources.get("键鼠源").settings.width, 800);
    assert.notEqual(mockSources.get("心率源").settings.width, 800);

    const statusJson = await (await fetch(`${base}/api/obs-sync/status`)).json();
    assert.equal(statusJson.password, undefined);
    assert.equal(statusJson.connected, true);

    setCalls.length = 0;
    await fetch(`${base}/api/input-config?profile=companion`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ scale: 55, mouseGap: 10 }),
    });
    await new Promise((r) => setTimeout(r, 320));
    assert.equal(setCalls.length, 0, "Companion edits must NOT resize OBS sources");

    await fetch(`${base}/api/input-config?profile=obs`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ scale: 60, mouseGap: 20 }),
    });
    await new Promise((r) => setTimeout(r, 360));
    assert.ok(
      setCalls.some((c) => c.inputName === "键鼠源" && c.overlay === true && c.inputSettings.width < 400),
      "OBS profile edit should trigger automatic OBS resize"
    );

    const resetRes = await (
      await fetch(`${base}/api/obs-sync/sync`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ resetTransform: true }),
      })
    ).json();
    assert.equal(resetRes.ok, true);
    assert.equal(resetRes.resetCount, 1);
    assert.equal(transformCalls.length, 1);
    assert.equal(transformCalls[0].sceneItemId, 11);
    assert.equal(transformCalls[0].sceneItemTransform.cropLeft, 0);
    assert.equal(transformCalls[0].sceneItemTransform.scaleX, 1);
  } finally {
    if (srvProc && srvProc.exitCode === null && srvProc.signalCode === null) {
      srvProc.kill();
      await new Promise((resolve) => {
        const timer = setTimeout(resolve, 2000);
        srvProc.once("exit", () => {
          clearTimeout(timer);
          resolve();
        });
      });
    }
    for (const s of mockSockets) s.destroy();
    await new Promise((resolve) => mockObs.close(() => resolve()));
    fs.rmSync(tmpDir, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
  }
});

test("POST /api/desktop-shortcut creates Windows shortcut in configured directory", async () => {
  if (process.platform !== "win32") return;
  const tmpData = fs.mkdtempSync(path.join(os.tmpdir(), "oss-lnk-data-"));
  const tmpDesktop = fs.mkdtempSync(path.join(os.tmpdir(), "oss-lnk-desk-"));
  const proc = spawnSuiteServer({
    cwd: REPO_ROOT,
    env: {
      ...process.env,
      PORT: "0",
      HISTORY_DIR: tmpData,
      DESKTOP_SHORTCUT_DIR: tmpDesktop,
      DISABLE_UDP_DISCOVERY: "1",
      AUTO_SPAWN_INPUT_AGENT: "0",
      DISABLE_NATIVE_OVERLAY: "1",
      DISABLE_OBS_SYNC: "1",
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
    });
    const res = await fetch(`http://127.0.0.1:${port}/api/desktop-shortcut`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: "{}",
    });
    assert.equal(res.status, 200);
    const body = await res.json();
    assert.equal(body.ok, true);
    assert.equal(body.shortcutName, "启动直播伴侣透明屏.lnk");
    assert.deepEqual(body.shortcuts, ["启动直播伴侣透明屏.lnk", "直播伴侣控制台.lnk"]);
    const lnkPath = path.join(tmpDesktop, "启动直播伴侣透明屏.lnk");
    const consoleLnkPath = path.join(tmpDesktop, "直播伴侣控制台.lnk");
    assert.ok(fs.existsSync(lnkPath));
    assert.ok(fs.existsSync(consoleLnkPath));
    const lnkBuf = fs.readFileSync(lnkPath);
    assert.ok(
      lnkBuf.includes(Buffer.from("launch-companion-screen.vbs", "utf16le")) ||
        lnkBuf.includes(Buffer.from("launch-companion-screen.vbs", "latin1")),
      "Shortcut must include launch-companion-screen.vbs in its arguments"
    );
    const consoleBuf = fs.readFileSync(consoleLnkPath);
    assert.ok(
      consoleBuf.includes(Buffer.from("-Action stage", "utf16le")) ||
        consoleBuf.includes(Buffer.from("-Action stage", "latin1")),
      "Console shortcut must include -Action stage in its arguments"
    );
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
    fs.rmSync(tmpData, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
    fs.rmSync(tmpDesktop, { recursive: true, force: true, maxRetries: 5, retryDelay: 50 });
  }
});

test("phone relay hello/ping/snapshot and UDP 3031 discovery return physical lanIps", async () => {
  const { default: dgram } = await import("node:dgram");
  const probeSock = dgram.createSocket("udp4");
  const udpPort = await new Promise((resolve) => {
    probeSock.bind(0, "127.0.0.1", () => resolve(probeSock.address().port));
  });
  await new Promise((resolve) => probeSock.close(resolve));

  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "oss-relay-disc-"));
  const proc = spawnSuiteServer({
    cwd: REPO_ROOT,
    env: {
      ...process.env,
      PORT: "0",
      DISCOVERY_PORT: String(udpPort),
      HISTORY_DIR: tmpDir,
      AUTO_SPAWN_INPUT_AGENT: "0",
      DISABLE_NATIVE_OVERLAY: "1",
      DISABLE_OBS_SYNC: "1",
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
    });

    const health = await (await fetch(`http://127.0.0.1:${port}/api/health`)).json();
    assert.equal(health.ok, true);
    assert.ok(Array.isArray(health.lanIps));

    const udpReply = await new Promise((resolve, reject) => {
      const cli = dgram.createSocket("udp4");
      const timer = setTimeout(() => {
        try { cli.close(); } catch {}
        reject(new Error("UDP discovery timed out"));
      }, 3000);
      cli.on("message", (msg) => {
        clearTimeout(timer);
        try { cli.close(); } catch {}
        resolve(JSON.parse(msg.toString("utf8")));
      });
      cli.send(Buffer.from("MIBAND_DISCOVER"), udpPort, "127.0.0.1");
    });
    assert.equal(udpReply.ok, true);
    assert.equal(udpReply.port, port);
    assert.ok(Array.isArray(udpReply.ips));

    const relay = await connectTestWs(port, "/ws-relay");
    const viewer = await connectTestWs(port, "/ws?role=pulse");
    try {
      relay.sendJson({ type: "hello", client: "android" });
      await relay.waitFor((m) => m.type === "hello_ack" && m.ok === true);
      relay.sendJson({ type: "ping" });
      await relay.waitFor((m) => m.type === "pong");
      relay.sendJson({ type: "snapshot", data: { bpm: 96, connected: true, stale: false, seq: 9 } });
      const snapMsg = await viewer.waitFor((m) => m.bpm === 96 && m.stale === false);
      assert.equal(snapMsg.bpm, 96);
    } finally {
      viewer.close();
      relay.close();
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
