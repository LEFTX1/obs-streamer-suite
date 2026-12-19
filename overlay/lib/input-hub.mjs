import fs from "node:fs";
import path from "node:path";
import { spawn } from "node:child_process";

export const VALID_INPUT_LAYOUTS = new Set([
  "wasd-minimal",
  "ultra-slim",
  "ow-combat",
  "moba-skill",
  "compact-keys",
]);

export const VALID_INPUT_THEMES = new Set([
  "cyber-outline",
  "neon-purple",
  "yt-red",
  "val-cyan",
  "glass-dark",
]);

export const DEFAULT_INPUT_CONFIG = {
  layout: "wasd-minimal",
  theme: "cyber-outline",
  accent: "#38bdf8",
  pressColor: "#07101d",
  pressBg: "#ffffff",
  scale: 90,
  keyboardScale: 100,
  mouseScale: 100,
  slant: 10,
  mouseGap: 20,
  borderWidth: 1.5,
  glow: 70,
  overallOpacity: 100,
  idleOpacity: 25,
  idleDelayMs: 3000,
  idleFill: 8,
  mouseBodyOpacity: 50,
  showMouse: true,
  showMove: false,
  moveSensitivity: 100,
  showApm: false,
  bpmSync: false,
  holdDeepen: true,
  obsFit: false,
  fadeMs: 75,
  editorId: "",
  userEdited: false,
  updatedAt: 0,
};

function clampNum(v, min, max, fallback) {
  const n = Number(v);
  if (!Number.isFinite(n)) return fallback;
  return Math.max(min, Math.min(max, n));
}

function isHexColor(s) {
  return typeof s === "string" && /^#[0-9a-fA-F]{6}$/.test(s);
}

export function sanitizeProfile(raw) {
  return String(raw || "").trim().toLowerCase() === "companion" ? "companion" : "obs";
}

export function sanitizeInputConfig(raw, current = DEFAULT_INPUT_CONFIG) {
  if (!raw || typeof raw !== "object") return null;
  const src = raw.type === "input_config" && raw.config ? raw.config : raw;
  return {
    layout: VALID_INPUT_LAYOUTS.has(src.layout) ? src.layout : current.layout,
    theme: VALID_INPUT_THEMES.has(src.theme) ? src.theme : current.theme,
    accent: isHexColor(src.accent) ? src.accent : current.accent,
    pressColor: isHexColor(src.pressColor) ? src.pressColor : current.pressColor,
    pressBg: isHexColor(src.pressBg) ? src.pressBg : current.pressBg,
    scale: Math.round(clampNum(src.scale, 20, 200, current.scale)),
    keyboardScale: Math.round(clampNum(src.keyboardScale, 50, 200, current.keyboardScale ?? 100)),
    mouseScale: Math.round(clampNum(src.mouseScale, 50, 200, current.mouseScale ?? 100)),
    slant: Math.round(clampNum(src.slant, 0, 18, current.slant)),
    mouseGap: Math.round(clampNum(src.mouseGap, 0, 180, current.mouseGap)),
    borderWidth: Math.round(clampNum(src.borderWidth, 1, 6, current.borderWidth) * 2) / 2,
    glow: Math.round(clampNum(src.glow, 0, 100, current.glow)),
    overallOpacity: Math.round(clampNum(src.overallOpacity, 15, 100, current.overallOpacity)),
    idleOpacity: Math.round(clampNum(src.idleOpacity, 0, 100, current.idleOpacity)),
    idleDelayMs: Math.round(clampNum(src.idleDelayMs, 0, 15000, current.idleDelayMs)),
    idleFill: Math.round(clampNum(src.idleFill, 0, 85, current.idleFill)),
    mouseBodyOpacity: Math.round(clampNum(src.mouseBodyOpacity, 0, 50, current.mouseBodyOpacity ?? 50)),
    showMouse: typeof src.showMouse === "boolean" ? src.showMouse : current.showMouse,
    showMove: typeof src.showMove === "boolean" ? src.showMove : current.showMove,
    moveSensitivity: Math.round(clampNum(src.moveSensitivity, 20, 300, current.moveSensitivity)),
    showApm: typeof src.showApm === "boolean" ? src.showApm : current.showApm,
    bpmSync: typeof src.bpmSync === "boolean" ? src.bpmSync : current.bpmSync,
    holdDeepen: typeof src.holdDeepen === "boolean" ? src.holdDeepen : (current.holdDeepen !== false),
    obsFit: typeof src.obsFit === "boolean" ? src.obsFit : !!current.obsFit,
    fadeMs: Math.round(clampNum(src.fadeMs, 0, 350, current.fadeMs)),
    editorId: typeof src.editorId === "string" ? src.editorId.slice(0, 32) : "",
    userEdited: true,
    updatedAt: Date.now(),
  };
}

export function createInputHub({
  historyDir,
  agentBinaryPath,
  broadcastViewerJson,
  autoSpawnAgent = false,
}) {
  const configFiles = {
    obs: path.join(historyDir, "input-config.json"),
    companion: path.join(historyDir, "input-config-companion.json"),
  };
  const configs = {
    obs: { ...DEFAULT_INPUT_CONFIG },
    companion: { ...DEFAULT_INPUT_CONFIG },
  };
  const loadProfileConfig = (prof, seed) => {
    try {
      if (fs.existsSync(configFiles[prof])) {
        const parsed = JSON.parse(fs.readFileSync(configFiles[prof], "utf8"));
        const clean = sanitizeInputConfig(parsed, seed);
        if (clean) {
          clean.userEdited = parsed.userEdited !== false;
          clean.updatedAt = typeof parsed.updatedAt === "number" ? parsed.updatedAt : Date.now();
          configs[prof] = clean;
          return;
        }
      }
    } catch (err) {
      console.warn(`[INPUT-CFG:${prof}] Load failed: ${err.message}`);
    }
    configs[prof] = { ...seed };
  };
  loadProfileConfig("obs", DEFAULT_INPUT_CONFIG);
  loadProfileConfig("companion", configs.obs);

  const saveTimers = { obs: null, companion: null };

  function saveConfig(profileRaw = "obs") {
    const prof = sanitizeProfile(profileRaw);
    if (saveTimers[prof]) {
      clearTimeout(saveTimers[prof]);
      saveTimers[prof] = null;
    }
    try {
      fs.mkdirSync(historyDir, { recursive: true });
      fs.writeFileSync(configFiles[prof], JSON.stringify(configs[prof], null, 2), "utf8");
    } catch (err) {
      console.warn(`[INPUT-CFG:${prof}] Save failed: ${err.message}`);
    }
  }

  function scheduleSaveConfig(profileRaw = "obs") {
    const prof = sanitizeProfile(profileRaw);
    if (saveTimers[prof]) clearTimeout(saveTimers[prof]);
    const timer = setTimeout(async () => {
      if (saveTimers[prof] !== timer) return;
      saveTimers[prof] = null;
      const tmpFile = `${configFiles[prof]}.tmp`;
      try {
        await fs.promises.mkdir(historyDir, { recursive: true });
        await fs.promises.writeFile(tmpFile, JSON.stringify(configs[prof], null, 2), "utf8");
        await fs.promises.rename(tmpFile, configFiles[prof]);
      } catch (err) {
        try { fs.unlinkSync(tmpFile); } catch {}
        console.warn(`[INPUT-CFG:${prof}] Async save failed: ${err.message}`);
      }
    }, 180);
    if (typeof timer.unref === "function") timer.unref();
    saveTimers[prof] = timer;
  }

  const activeKeys = new Map();
  const simulatedKeyTimers = new Map();
  const pressTimestamps = [];
  let pressHead = 0;
  const wsAgentSockets = new Set();
  let childProc = null;
  let childRespawnTimer = null;
  let consecutiveChildExits = 0;
  let stopped = false;
  let pendingMoveDx = 0;
  let pendingMoveDy = 0;
  let moveFlushTimer = null;

  function flushCoalescedMoves() {
    if (moveFlushTimer) {
      clearTimeout(moveFlushTimer);
      moveFlushTimer = null;
    }
    if (pendingMoveDx !== 0 || pendingMoveDy !== 0) {
      const dx = pendingMoveDx;
      const dy = pendingMoveDy;
      pendingMoveDx = 0;
      pendingMoveDy = 0;
      emitViewer({
        type: "input_move",
        dx,
        dy,
        ts: Date.now(),
      });
    }
  }

  const status = {
    agentConnected: false,
    mode: "none",
    pid: null,
    winsta: "",
    desktop: "",
    elevated: false,
    registered: false,
    regErr: 0,
    eventCount: 0,
    lastEventTs: 0,
    lastHelloTs: 0,
    lastMoveTs: 0,
    desktopWarning: "",
    kps: 0,
    apm: 0,
  };

  function pruneMetrics(now = Date.now()) {
    const oneSecAgo = now - 1000;
    const oneMinAgo = now - 60000;
    const len = pressTimestamps.length;
    while (pressHead < len && pressTimestamps[pressHead] < oneMinAgo) {
      pressHead++;
    }
    if (pressHead >= 512) {
      pressTimestamps.splice(0, pressHead);
      pressHead = 0;
    }
    let recentSec = 0;
    for (let i = pressTimestamps.length - 1; i >= pressHead; i--) {
      if (pressTimestamps[i] >= oneSecAgo) recentSec++;
      else break;
    }
    status.kps = recentSec;
    status.apm = pressTimestamps.length - pressHead;
  }

  function refreshDesktopWarning() {
    if (status.desktop && status.desktop.toLowerCase() !== "default") {
      status.desktopWarning =
        `当前代理运行在隔离桌面 (${status.winsta}\\${status.desktop})，无法直接接收主桌面键鼠。请从常规桌面双击 start-suite.bat 启动桌面代理。`;
    } else if (status.agentConnected && !status.registered) {
      status.desktopWarning = `Raw Input 注册失败 (Win32 err=${status.regErr})`;
    } else {
      status.desktopWarning = "";
    }
  }

  const resolvedAgentPath = agentBinaryPath || "";
  let cachedBinaryPresent = Boolean(resolvedAgentPath && fs.existsSync(resolvedAgentPath));

  function getStatusSnapshot() {
    pruneMetrics();
    if (!cachedBinaryPresent && resolvedAgentPath) {
      cachedBinaryPresent = fs.existsSync(resolvedAgentPath);
    }
    return {
      ...status,
      activeCodes: activeKeys.size === 0 ? [] : Array.from(activeKeys.keys()),
      binaryPresent: cachedBinaryPresent,
      agentBinaryPath: resolvedAgentPath,
    };
  }

  function emitViewer(obj, excludeSocket = null) {
    if (typeof broadcastViewerJson === "function") {
      broadcastViewerJson(obj, excludeSocket);
    }
  }

  function handleAgentPayload(msg, modeLabel = "ws-agent") {
    if (!msg || typeof msg !== "object") return false;
    const now = Date.now();

    if (msg.type === "agent_hello") {
      status.agentConnected = true;
      status.mode = modeLabel;
      status.pid = typeof msg.pid === "number" ? msg.pid : null;
      status.winsta = typeof msg.winsta === "string" ? msg.winsta : "";
      status.desktop = typeof msg.desktop === "string" ? msg.desktop : "";
      status.elevated = Boolean(msg.elevated);
      status.registered = Boolean(msg.registered);
      status.regErr = Number(msg.regErr || 0);
      status.lastHelloTs = now;
      refreshDesktopWarning();
      emitViewer({ type: "input_status", status: getStatusSnapshot() });
      return true;
    }

    if (msg.type === "input_event" && typeof msg.code === "string" && msg.code) {
      const code = msg.code.slice(0, 24);
      const kind = typeof msg.kind === "string" ? msg.kind : "key";
      const down = Boolean(msg.down);
      const delta = typeof msg.delta === "number" ? msg.delta : 0;

      if (kind === "wheel") {
        pressTimestamps.push(now);
      } else if (down) {
        if (!activeKeys.has(code)) {
          pressTimestamps.push(now);
        }
        activeKeys.set(code, now);
        if (simulatedKeyTimers.has(code)) {
          clearTimeout(simulatedKeyTimers.get(code));
          simulatedKeyTimers.delete(code);
        }
        if (modeLabel === "ws-test") {
          const timer = setTimeout(() => {
            simulatedKeyTimers.delete(code);
            if (activeKeys.has(code)) {
              activeKeys.delete(code);
              emitViewer({ type: "input_event", kind, code, down: false, ts: Date.now() });
            }
          }, 2500);
          if (typeof timer.unref === "function") timer.unref();
          simulatedKeyTimers.set(code, timer);
        }
      } else {
        if (simulatedKeyTimers.has(code)) {
          clearTimeout(simulatedKeyTimers.get(code));
          simulatedKeyTimers.delete(code);
        }
        activeKeys.delete(code);
      }

      status.eventCount += 1;
      status.lastEventTs = now;
      if (modeLabel !== "http-test" && !status.agentConnected) {
        status.agentConnected = true;
        status.mode = modeLabel;
      }
      pruneMetrics(now);
      emitViewer({
        type: "input_event",
        kind,
        code,
        down,
        delta,
        kps: status.kps,
        apm: status.apm,
        ts: now,
      });
      return true;
    }

    if (msg.type === "input_move") {
      const dx = clampNum(msg.dx, -2000, 2000, 0);
      const dy = clampNum(msg.dy, -2000, 2000, 0);
      if (dx === 0 && dy === 0) return false;
      status.lastMoveTs = now;
      status.eventCount += 1;
      status.lastEventTs = now;
      pendingMoveDx += dx;
      pendingMoveDy += dy;
      if (!moveFlushTimer) {
        moveFlushTimer = setTimeout(flushCoalescedMoves, 16);
        if (typeof moveFlushTimer.unref === "function") moveFlushTimer.unref();
      }
      return true;
    }

    if (msg.type === "clear_all") {
      for (const timer of simulatedKeyTimers.values()) clearTimeout(timer);
      simulatedKeyTimers.clear();
      pendingMoveDx = 0;
      pendingMoveDy = 0;
      if (moveFlushTimer) {
        clearTimeout(moveFlushTimer);
        moveFlushTimer = null;
      }
      activeKeys.clear();
      emitViewer({ type: "input_clear", ts: now });
      return true;
    }

    return false;
  }

  function updateConfig(raw, excludeSocket = null, profileRaw = null) {
    const prof = sanitizeProfile(profileRaw || raw?.profile);
    const clean = sanitizeInputConfig(raw, configs[prof]);
    if (!clean) return null;
    configs[prof] = clean;
    if (excludeSocket !== null) scheduleSaveConfig(prof);
    else saveConfig(prof);
    emitViewer({ type: "input_config", profile: prof, config: configs[prof] }, excludeSocket);
    return configs[prof];
  }

  function handleAgentSocketDisconnected(sock) {
    wsAgentSockets.delete(sock);
    if (wsAgentSockets.size === 0 && !childProc) {
      status.agentConnected = false;
      status.mode = "none";
      activeKeys.clear();
      emitViewer({ type: "input_clear", ts: Date.now() });
      emitViewer({ type: "input_status", status: getStatusSnapshot() });
    }
  }

  function attachAgentSocket(sock, createWsReader) {
    wsAgentSockets.add(sock);
    status.agentConnected = true;
    status.mode = "ws-agent";
    const reader = createWsReader(
      (text) => {
        try {
          const parsed = JSON.parse(text);
          handleAgentPayload(parsed, "ws-agent");
        } catch {}
      },
      () => handleAgentSocketDisconnected(sock)
    );
    sock.on("data", (chunk) => reader.push(chunk, sock));
    sock.on("close", () => handleAgentSocketDisconnected(sock));
    sock.on("error", () => handleAgentSocketDisconnected(sock));
  }

  function startChildAgentIfEnabled() {
    if (stopped || !autoSpawnAgent || process.platform !== "win32") return false;
    if (!agentBinaryPath || !fs.existsSync(agentBinaryPath) || childProc) return false;
    if (childRespawnTimer) {
      clearTimeout(childRespawnTimer);
      childRespawnTimer = null;
    }

    const spawnedAt = Date.now();
    const proc = spawn(agentBinaryPath, ["--stdout", "--allow-multiple"], {
      windowsHide: true,
      stdio: ["ignore", "pipe", "pipe"],
    });
    childProc = proc;
    let buf = "";

    proc.stdout.setEncoding("utf8");
    proc.stdout.on("data", (chunk) => {
      buf += chunk;
      let start = 0;
      let idx = buf.indexOf("\n", start);
      while (idx !== -1) {
        const line = buf.slice(start, idx).trim();
        start = idx + 1;
        if (line) {
          try {
            const obj = JSON.parse(line);
            if (obj.type === "agent_hello") {
              consecutiveChildExits = 0;
            }
            if (wsAgentSockets.size === 0 || obj.type !== "agent_hello") {
              handleAgentPayload(obj, "child-stdout");
            }
          } catch {}
        }
        idx = buf.indexOf("\n", start);
      }
      if (start > 0) {
        buf = start >= buf.length ? "" : buf.slice(start);
      }
    });

    proc.stderr.setEncoding("utf8");
    proc.stderr.on("data", (chunk) => {
      const msg = chunk.trim();
      if (msg) console.warn(`[INPUT-AGENT] ${msg}`);
    });

    proc.on("exit", (code) => {
      if (childProc === proc) childProc = null;
      if (wsAgentSockets.size === 0) {
        status.agentConnected = false;
        status.mode = "none";
        activeKeys.clear();
        emitViewer({ type: "input_status", status: getStatusSnapshot() });
      }
      if (!stopped && autoSpawnAgent) {
        if (Date.now() - spawnedAt > 10000) {
          consecutiveChildExits = 0;
        }
        consecutiveChildExits += 1;
        const delayMs = Math.min(10000, 1000 * Math.pow(2, Math.min(3, consecutiveChildExits - 1)));
        console.warn(`[INPUT-AGENT] exited with code ${code}; restarting in ${delayMs}ms`);
        childRespawnTimer = setTimeout(() => {
          childRespawnTimer = null;
          startChildAgentIfEnabled();
        }, delayMs);
        if (typeof childRespawnTimer.unref === "function") childRespawnTimer.unref();
      }
    });
    return true;
  }

  function stop() {
    stopped = true;
    if (saveTimers.obs) saveConfig("obs");
    if (saveTimers.companion) saveConfig("companion");
    if (childRespawnTimer) {
      clearTimeout(childRespawnTimer);
      childRespawnTimer = null;
    }
    if (moveFlushTimer) {
      clearTimeout(moveFlushTimer);
      moveFlushTimer = null;
    }
    pendingMoveDx = 0;
    pendingMoveDy = 0;
    for (const timer of simulatedKeyTimers.values()) clearTimeout(timer);
    simulatedKeyTimers.clear();
    for (const sock of wsAgentSockets) {
      try {
        sock.destroy();
      } catch {}
    }
    wsAgentSockets.clear();
    if (childProc) {
      try {
        childProc.kill();
      } catch {}
      childProc = null;
    }
  }

  return {
    getConfig: (profileRaw = "obs") => configs[sanitizeProfile(profileRaw)],
    updateConfig,
    getStatusSnapshot,
    handleAgentPayload,
    attachAgentSocket,
    startChildAgentIfEnabled,
    getInitialWsFrames: (profileRaw = "obs") => {
      const prof = sanitizeProfile(profileRaw);
      return [
        { type: "input_config", profile: prof, config: configs[prof] },
        { type: "input_status", status: getStatusSnapshot() },
      ];
    },
    stop,
  };
}
