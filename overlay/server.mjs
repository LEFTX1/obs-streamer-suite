import http from "node:http";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import crypto from "node:crypto";
import dgram from "node:dgram";
import { fileURLToPath } from "node:url";
import { createInputHub, DEFAULT_INPUT_CONFIG, sanitizeInputConfig } from "./lib/input-hub.mjs";
import { createNativeOverlayManager } from "./lib/native-overlay-manager.mjs";
import {
  DEFAULT_GEAR_CONFIG,
  DEFAULT_STAGE_CONFIG,
  MAX_STAGE_PRESETS,
  defaultCamConfigForSlot,
  sanitizeCamConfig,
  sanitizeCamSlot,
  sanitizeGearConfig,
  sanitizePresetId,
  sanitizePresetName,
  sanitizeStageConfig,
  sanitizeStagePresetStore,
} from "./lib/suite-configs.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const HTML_PATH = path.join(__dirname, "index.html");
const CAM_HTML_PATH = path.join(__dirname, "cam.html");
const INPUT_HTML_PATH = path.join(__dirname, "input.html");
const GEAR_HTML_PATH = path.join(__dirname, "gear.html");
const STAGE_HTML_PATH = path.join(__dirname, "stage.html");
const ASSETS_DIR = path.join(__dirname, "assets");
const RAWINPUT_AGENT_BIN = path.join(__dirname, "bin", "rawinput-agent.exe");
const SUITE_OVERLAY_BIN = path.join(__dirname, "bin", "suite-overlay.exe");
const HISTORY_DIR = process.env.HISTORY_DIR ? path.resolve(process.env.HISTORY_DIR) : path.join(__dirname, "data");
const HISTORY_FILE = path.join(HISTORY_DIR, "pulse-history.csv");
const CAM_CONFIG_FILE = path.join(HISTORY_DIR, "cam-config.json");
const GEAR_CONFIG_FILE = path.join(HISTORY_DIR, "gear-config.json");
const STAGE_CONFIG_FILE = path.join(HISTORY_DIR, "stage-config.json");
const STAGE_PRESETS_FILE = path.join(HISTORY_DIR, "stage-presets.json");
const STYLE_CONFIG_FILE = path.join(HISTORY_DIR, "style-config.json");
const MAX_HISTORY_POINTS = 30000;
const RELEASE_APK_PATH = path.resolve(__dirname, "../android/app/build/outputs/apk/release/app-release.apk");
const DEBUG_APK_PATH = path.resolve(__dirname, "../android/app/build/outputs/apk/debug/app-debug.apk");
const PORT = process.env.PORT !== undefined && process.env.PORT !== "" ? Number(process.env.PORT) : 3030;
const AUTO_SPAWN_INPUT_AGENT = process.env.AUTO_SPAWN_INPUT_AGENT !== "0";
const DISABLE_UDP_DISCOVERY = process.env.DISABLE_UDP_DISCOVERY === "1";
const DEMO_ON_START = process.argv.includes("--demo") || process.env.DEMO === "1";

let historyPoints = [];
let pendingHistoryRows = [];
let historyFlushTimer = null;
let diskRowCount = 0;
let isHistoryFlushing = false;
let historyEpoch = 0;

function loadPersistedHistory() {
  try {
    if (!fs.existsSync(HISTORY_FILE)) return;
    const raw = fs.readFileSync(HISTORY_FILE, "utf8");
    const lines = raw.split(/\r?\n/);
    const loaded = [];
    for (const line of lines) {
      const trimmed = line.trim();
      if (!trimmed) continue;
      const comma = trimmed.indexOf(",");
      if (comma <= 0) continue;
      const ts = Number(trimmed.slice(0, comma));
      const bpm = Number(trimmed.slice(comma + 1));
      if (Number.isFinite(ts) && ts > 0 && Number.isFinite(bpm) && bpm >= 20 && bpm <= 260) {
        loaded.push({ ts, bpm });
      }
    }
    diskRowCount = loaded.length;
    historyPoints = loaded.length > MAX_HISTORY_POINTS ? loaded.slice(loaded.length - MAX_HISTORY_POINTS) : loaded;
    console.log(`[HISTORY] Loaded ${historyPoints.length} persisted samples from ${HISTORY_FILE}`);
  } catch (err) {
    console.warn(`[HISTORY WARN] failed to load: ${err.message}`);
  }
}

async function flushPersistedHistoryAsync() {
  if (isHistoryFlushing || pendingHistoryRows.length === 0) return;
  isHistoryFlushing = true;
  const epoch = historyEpoch;
  const rows = pendingHistoryRows.splice(0, pendingHistoryRows.length);
  try {
    await fs.promises.mkdir(HISTORY_DIR, { recursive: true });
    if (epoch !== historyEpoch) return;
    if (diskRowCount + rows.length >= MAX_HISTORY_POINTS + 2000) {
      const snapshotText = historyPoints.map((p) => `${p.ts},${p.bpm}\n`).join("");
      const tmpPath = HISTORY_FILE + ".tmp";
      await fs.promises.writeFile(tmpPath, snapshotText, "utf8");
      if (epoch !== historyEpoch) {
        try { await fs.promises.unlink(tmpPath); } catch {}
        return;
      }
      await fs.promises.rename(tmpPath, HISTORY_FILE);
      diskRowCount = historyPoints.length;
    } else {
      const chunk = rows.map((p) => `${p.ts},${p.bpm}\n`).join("");
      if (epoch !== historyEpoch) return;
      await fs.promises.appendFile(HISTORY_FILE, chunk, "utf8");
      diskRowCount += rows.length;
    }
  } catch (err) {
    console.warn(`[HISTORY WARN] async flush failed: ${err.message}`);
  } finally {
    isHistoryFlushing = false;
  }
}

function flushPersistedHistorySync() {
  if (pendingHistoryRows.length === 0) return;
  const rows = pendingHistoryRows.splice(0, pendingHistoryRows.length);
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    if (diskRowCount + rows.length >= MAX_HISTORY_POINTS + 2000) {
      const allText = historyPoints.map((p) => `${p.ts},${p.bpm}\n`).join("");
      fs.writeFileSync(HISTORY_FILE, allText, "utf8");
      diskRowCount = historyPoints.length;
    } else {
      const chunk = rows.map((p) => `${p.ts},${p.bpm}\n`).join("");
      fs.appendFileSync(HISTORY_FILE, chunk, "utf8");
      diskRowCount += rows.length;
    }
  } catch (err) {
    console.warn(`[HISTORY WARN] flush failed: ${err.message}`);
  }
}

function appendHistorySample(ts, bpm) {
  if (!Number.isFinite(ts) || ts <= 0 || !Number.isFinite(bpm) || bpm <= 0) return;
  const pt = { ts, bpm };
  historyPoints.push(pt);
  pendingHistoryRows.push(pt);
  if (historyPoints.length > MAX_HISTORY_POINTS) {
    historyPoints.splice(0, historyPoints.length - MAX_HISTORY_POINTS);
  }
  if (pendingHistoryRows.length >= 20) {
    void flushPersistedHistoryAsync();
  }
}

function tierOfBpm(bpm) {
  const highTh = currentStyle?.highBpm ?? 105;
  const midTh = currentStyle?.midBpm ?? 92;
  if (bpm >= highTh) return "high";
  if (bpm >= midTh) return "mid";
  return "low";
}

function lowerBoundTs(points, targetTs) {
  let lo = 0;
  let hi = points.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (points[mid].ts < targetTs) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

function upperBoundTs(points, targetTs) {
  let lo = 0;
  let hi = points.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (points[mid].ts <= targetTs) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

let cachedAllHistoryKey = "";
let cachedAllHistoryJson = "";

function invalidateHistoryCache() {
  cachedAllHistoryKey = "";
  cachedAllHistoryJson = "";
}

function queryHistoryPayload(rangeKey = "all", maxOutputPoints = 420, endMsParam = null) {
  const nowMs = Date.now();
  const normalizedRange = String(rangeKey || "all").trim().toLowerCase();
  const rangeMap = { "10m": 10 * 60000, "30m": 30 * 60000, "1h": 60 * 60000, "6h": 6 * 60 * 60000 };
  const windowMs = rangeMap[normalizedRange] || null;
  const totalCount = historyPoints.length;
  const earliestTs = totalCount > 0 ? historyPoints[0].ts : 0;
  const latestTs = totalCount > 0 ? historyPoints[totalCount - 1].ts : 0;

  let windowEnd = nowMs;
  let windowStart = earliestTs;
  let startIdx = 0;
  let endIdx = totalCount;
  if (windowMs) {
    const reqEnd = Number.isFinite(endMsParam) && endMsParam > 0 ? Math.min(endMsParam, nowMs) : nowMs;
    windowEnd = reqEnd;
    windowStart = reqEnd - windowMs;
    startIdx = lowerBoundTs(historyPoints, windowStart);
    endIdx = upperBoundTs(historyPoints, windowEnd);
  } else {
    windowStart = earliestTs;
    windowEnd = latestTs;
  }
  const filteredLen = Math.max(0, endIdx - startIdx);

  if (filteredLen === 0) {
    return {
      ok: true,
      range: normalizedRange,
      totalCount,
      earliestTs,
      latestTs,
      windowStart,
      windowEnd,
      summary: { count: 0, minBpm: 0, minTs: 0, maxBpm: 0, maxTs: 0, avgBpm: 0, firstTs: 0, lastTs: 0, lowPct: 0, midPct: 0, highPct: 0 },
      points: [],
      events: []
    };
  }

  let minBpm = Infinity, minTs = 0, maxBpm = -Infinity, maxTs = 0, sum = 0;
  let low = 0, mid = 0, high = 0;
  for (let i = startIdx; i < endIdx; i++) {
    const p = historyPoints[i];
    sum += p.bpm;
    if (p.bpm < minBpm) { minBpm = p.bpm; minTs = p.ts; }
    if (p.bpm > maxBpm) { maxBpm = p.bpm; maxTs = p.ts; }
    const t = tierOfBpm(p.bpm);
    if (t === "low") low++;
    else if (t === "mid") mid++;
    else high++;
  }
  const total = filteredLen;
  const lowPct = Math.round((low * 100) / total);
  const midPct = Math.round((mid * 100) / total);
  const highPct = Math.max(0, 100 - lowPct - midPct);
  const summary = {
    count: total,
    minBpm,
    minTs,
    maxBpm,
    maxTs,
    avgBpm: Math.round(sum / total),
    firstTs: historyPoints[startIdx].ts,
    lastTs: historyPoints[endIdx - 1].ts,
    lowPct,
    midPct,
    highPct
  };

  let curve;
  if (filteredLen > maxOutputPoints && maxOutputPoints >= 4) {
    const bucketCount = Math.max(1, Math.floor(maxOutputPoints / 2));
    curve = [];
    for (let b = 0; b < bucketCount; b++) {
      const bStart = startIdx + Math.floor((b * total) / bucketCount);
      const bEnd = startIdx + Math.min(total, Math.floor(((b + 1) * total) / bucketCount));
      if (bStart >= bEnd) continue;
      let mn = historyPoints[bStart], mx = historyPoints[bStart];
      for (let i = bStart + 1; i < bEnd; i++) {
        const cur = historyPoints[i];
        if (cur.bpm < mn.bpm) mn = cur;
        if (cur.bpm > mx.bpm) mx = cur;
      }
      if (mn === mx || mn.ts === mx.ts) curve.push(mn);
      else if (mn.ts < mx.ts) { curve.push(mn); curve.push(mx); }
      else { curve.push(mx); curve.push(mn); }
    }
    const lastPt = historyPoints[endIdx - 1];
    if (curve.length === 0 || curve[curve.length - 1].ts !== lastPt.ts) curve.push(lastPt);
  } else {
    curve = historyPoints.slice(startIdx, endIdx);
  }

  const events = [];
  const firstPt = historyPoints[startIdx];
  events.push({ ts: firstPt.ts, bpm: firstPt.bpm, tier: tierOfBpm(firstPt.bpm), kind: "START", title: "开始采集" });
  let prevTier = tierOfBpm(firstPt.bpm);
  let pendingTier = null;
  let pendingCount = 0;
  let lastTransTs = firstPt.ts;
  let lastCheckTs = firstPt.ts;
  let addedPeak = firstPt.ts === summary.maxTs;
  let addedMin = firstPt.ts === summary.minTs;

  function crossesWithHysteresis(bpm, curTier, targetTier) {
    if (targetTier === curTier) return false;
    const midTh = currentStyle?.midBpm ?? 92;
    const highTh = currentStyle?.highBpm ?? 105;
    if (curTier === "low" && targetTier === "mid") return bpm >= midTh + 2;
    if (curTier === "mid" && targetTier === "low") return bpm <= midTh - 3;
    if (targetTier === "high") return bpm >= highTh + 1;
    if (curTier === "high") return bpm <= highTh - 3;
    return true;
  }

  for (let i = startIdx + 1; i < endIdx; i++) {
    const prevPt = historyPoints[i - 1];
    const p = historyPoints[i];
    const t = tierOfBpm(p.bpm);
    const gapMs = p.ts - prevPt.ts;

    if (gapMs > 30000) {
      events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: "RESUME", title: `中断 ${Math.round(gapMs / 1000)}s 后恢复采集` });
      prevTier = t;
      pendingTier = null;
      pendingCount = 0;
      lastCheckTs = p.ts;
    }
    if (!addedPeak && p.ts === summary.maxTs && summary.maxBpm > summary.minBpm) {
      addedPeak = true;
      events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: "PEAK", title: t === "high" ? "残局最高峰值" : "时段最高心率" });
    }
    if (!addedMin && p.ts === summary.minTs && summary.maxBpm > summary.minBpm) {
      addedMin = true;
      events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: "LOW", title: "最低平静点" });
    }
    if (t !== prevTier) {
      if (t === pendingTier) pendingCount++;
      else { pendingTier = t; pendingCount = 1; }
      const confirmed = crossesWithHysteresis(p.bpm, prevTier, t) || pendingCount >= 2;
      if (confirmed && p.ts - lastTransTs >= 10000) {
        lastTransTs = p.ts;
        lastCheckTs = p.ts;
        const title = t === "high" ? "进入高能爆表" : (t === "mid" ? (prevTier === "low" ? "进入对枪升温" : "回落至对枪区") : "回落冷静区间");
        events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: `TIER_${t.toUpperCase()}`, title });
        prevTier = t;
        pendingTier = null;
        pendingCount = 0;
      }
    } else {
      pendingTier = null;
      pendingCount = 0;
      if (p.ts - lastCheckTs >= 5 * 60000) {
        lastCheckTs = p.ts;
        events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: "TICK", title: "持续记录中" });
      }
    }
  }
  const tailPt = historyPoints[endIdx - 1];
  if (events[events.length - 1]?.ts !== tailPt.ts) {
    events.push({ ts: tailPt.ts, bpm: tailPt.bpm, tier: tierOfBpm(tailPt.bpm), kind: "LATEST", title: "最新心率" });
  }
  events.sort((a, b) => b.ts - a.ts);

  return {
    ok: true,
    range: normalizedRange,
    totalCount,
    earliestTs,
    latestTs,
    windowStart,
    windowEnd,
    summary,
    points: curve,
    events: events.slice(0, 60)
  };
}

function queryHistoryJsonCached(rangeKey = "all", maxOutputPoints = 420, endMsParam = null) {
  const normalizedRange = String(rangeKey || "all").trim().toLowerCase();
  if (normalizedRange === "all" && maxOutputPoints === 420 && (!endMsParam || !Number.isFinite(endMsParam))) {
    const tailTs = historyPoints.length > 0 ? historyPoints[historyPoints.length - 1].ts : 0;
    const key = `${historyEpoch}:${historyPoints.length}:${tailTs}:${currentStyle?.midBpm ?? 92}:${currentStyle?.highBpm ?? 105}`;
    if (key === cachedAllHistoryKey && cachedAllHistoryJson) {
      return cachedAllHistoryJson;
    }
    const json = JSON.stringify(queryHistoryPayload(normalizedRange, maxOutputPoints, endMsParam));
    cachedAllHistoryKey = key;
    cachedAllHistoryJson = json;
    return json;
  }
  return JSON.stringify(queryHistoryPayload(normalizedRange, maxOutputPoints, endMsParam));
}

const pendingAsyncSaves = new Map();

function cancelPendingAsyncSave(key) {
  const entry = pendingAsyncSaves.get(key);
  if (entry) {
    clearTimeout(entry.timer);
    pendingAsyncSaves.delete(key);
  }
}

function scheduleAsyncSave(key, filePath, getJson) {
  const prev = pendingAsyncSaves.get(key);
  if (prev) clearTimeout(prev.timer);
  const timer = setTimeout(async () => {
    const cur = pendingAsyncSaves.get(key);
    if (!cur || cur.timer !== timer) return;
    pendingAsyncSaves.delete(key);
    const tmpPath = `${filePath}.tmp`;
    try {
      await fs.promises.mkdir(HISTORY_DIR, { recursive: true });
      await fs.promises.writeFile(tmpPath, cur.getJson(), "utf8");
      await fs.promises.rename(tmpPath, filePath);
    } catch (err) {
      try { fs.unlinkSync(tmpPath); } catch {}
      console.warn(`[ASYNC-CFG:${key}] Save failed: ${err.message}`);
    }
  }, 180);
  if (typeof timer.unref === "function") timer.unref();
  pendingAsyncSaves.set(key, { timer, filePath, getJson });
}

function flushPendingAsyncSavesSync() {
  for (const [key, entry] of pendingAsyncSaves.entries()) {
    clearTimeout(entry.timer);
    try {
      fs.mkdirSync(HISTORY_DIR, { recursive: true });
      fs.writeFileSync(entry.filePath, entry.getJson(), "utf8");
    } catch (err) {
      console.warn(`[ASYNC-CFG:${key}] Flush failed: ${err.message}`);
    }
  }
  pendingAsyncSaves.clear();
}

function shutdownGracefully() {
  clearInterval(historyFlushTimer);
  flushPendingAsyncSavesSync();
  flushPersistedHistorySync();
  if (typeof inputHub !== "undefined" && inputHub) {
    inputHub.stop();
  }
  if (typeof nativeOverlayMgr !== "undefined" && nativeOverlayMgr) {
    nativeOverlayMgr.stop();
  }
  process.exit(0);
}

loadPersistedHistory();
historyFlushTimer = setInterval(() => {
  void flushPersistedHistoryAsync();
}, 3000);
if (typeof historyFlushTimer.unref === "function") historyFlushTimer.unref();
process.on("SIGINT", shutdownGracefully);
process.on("SIGTERM", shutdownGracefully);
process.on("SIGBREAK", shutdownGracefully);

let current = {
  bpm: 0,
  heart_rate: 0,
  sensor_contact: null,
  connected: false,
  stale: true,
  mock: false,
  ble_state: "IDLE",
  device: "等待手机反向推流...",
  address: null,
  rr_ms: [],
  seq: 1,
  ts: Date.now()
};

let currentStyle = {
  theme: "neon",
  scale: 100,
  fontSize: 68,
  bgAlpha: -1,
  zoneColor: true,
  customColor: "#ff3b6b",
  midBpm: 92,
  highBpm: 105,
  showHeart: true,
  showEcg: true,
  showUnit: true,
  showMeta: true
};

const VALID_THEMES = new Set(["neon", "ecg", "cyber", "glass", "ring", "pixel"]);

const camConfigs = new Map();

function camConfigPathForSlot(slot) {
  const s = sanitizeCamSlot(slot);
  return s === "main" ? CAM_CONFIG_FILE : path.join(HISTORY_DIR, `cam-config-${s}.json`);
}

function getCamConfig(slot = "main") {
  const s = sanitizeCamSlot(slot);
  if (!camConfigs.has(s)) {
    const def = defaultCamConfigForSlot(s);
    const filePath = camConfigPathForSlot(s);
    try {
      if (fs.existsSync(filePath)) {
        const raw = JSON.parse(fs.readFileSync(filePath, "utf8"));
        const clean = sanitizeCamConfig(raw, def);
        if (clean) {
          clean.userEdited = raw.userEdited !== false;
          clean.updatedAt = typeof raw.updatedAt === "number" ? raw.updatedAt : Date.now();
          camConfigs.set(s, clean);
          return clean;
        }
      }
    } catch (err) {
      console.warn(`[CAM-CFG:${s}] Load failed: ${err.message}`);
    }
    camConfigs.set(s, def);
  }
  return camConfigs.get(s);
}

function loadAllCamConfigs() {
  getCamConfig("main");
  getCamConfig("hand");
}

function saveCamConfig(slot = "main") {
  const s = sanitizeCamSlot(slot);
  cancelPendingAsyncSave(`cam:${s}`);
  const cfg = getCamConfig(s);
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    fs.writeFileSync(camConfigPathForSlot(s), JSON.stringify(cfg, null, 2), "utf8");
  } catch (err) {
    console.warn(`[CAM-CFG:${s}] Save failed: ${err.message}`);
  }
}

function scheduleCamConfigSave(slot = "main") {
  const s = sanitizeCamSlot(slot);
  scheduleAsyncSave(`cam:${s}`, camConfigPathForSlot(s), () => JSON.stringify(getCamConfig(s), null, 2));
}

loadAllCamConfigs();

let currentGearConfig = {
  ...DEFAULT_GEAR_CONFIG,
  games: DEFAULT_GEAR_CONFIG.games.map((g) => ({ ...g })),
  peripherals: { ...DEFAULT_GEAR_CONFIG.peripherals },
  stats: { ...DEFAULT_GEAR_CONFIG.stats },
  pages: [...DEFAULT_GEAR_CONFIG.pages],
};

function loadGearConfig() {
  try {
    if (!fs.existsSync(GEAR_CONFIG_FILE)) return;
    const raw = JSON.parse(fs.readFileSync(GEAR_CONFIG_FILE, "utf8"));
    const clean = sanitizeGearConfig(raw, currentGearConfig);
    if (clean) {
      clean.userEdited = raw.userEdited !== false;
      clean.updatedAt = typeof raw.updatedAt === "number" ? raw.updatedAt : Date.now();
      currentGearConfig = clean;
    }
  } catch (err) {
    console.warn(`[GEAR-CFG] Load failed: ${err.message}`);
  }
}

function saveGearConfig() {
  cancelPendingAsyncSave("gear");
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    fs.writeFileSync(GEAR_CONFIG_FILE, JSON.stringify(currentGearConfig, null, 2), "utf8");
  } catch (err) {
    console.warn(`[GEAR-CFG] Save failed: ${err.message}`);
  }
}

function scheduleGearConfigSave() {
  scheduleAsyncSave("gear", GEAR_CONFIG_FILE, () => JSON.stringify(currentGearConfig, null, 2));
}

loadGearConfig();

let currentStageConfig = {
  ...DEFAULT_STAGE_CONFIG,
  widgets: Object.fromEntries(
    Object.entries(DEFAULT_STAGE_CONFIG.widgets).map(([k, v]) => [k, { ...v }])
  ),
};

function loadStageConfig() {
  try {
    if (!fs.existsSync(STAGE_CONFIG_FILE)) return;
    const raw = JSON.parse(fs.readFileSync(STAGE_CONFIG_FILE, "utf8"));
    const clean = sanitizeStageConfig(raw, currentStageConfig);
    if (clean) {
      clean.userEdited = raw.userEdited !== false;
      clean.updatedAt = typeof raw.updatedAt === "number" ? raw.updatedAt : Date.now();
      currentStageConfig = clean;
    }
  } catch (err) {
    console.warn(`[STAGE-CFG] Load failed: ${err.message}`);
  }
}

function saveStageConfig() {
  cancelPendingAsyncSave("stage");
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    fs.writeFileSync(STAGE_CONFIG_FILE, JSON.stringify(currentStageConfig, null, 2), "utf8");
  } catch (err) {
    console.warn(`[STAGE-CFG] Save failed: ${err.message}`);
  }
}

function scheduleStageConfigSave() {
  scheduleAsyncSave("stage", STAGE_CONFIG_FILE, () => JSON.stringify(currentStageConfig, null, 2));
}

loadStageConfig();

const wsViewers = new Set();
const wsPhoneRelays = new Set();
const sseClients = new Set();
const waitResolvers = new Set();

const EMPTY_BUF = Buffer.alloc(0);

function writeWsHeader(buf, opcode, len) {
  buf[0] = 0x80 | (opcode & 0x0f);
  if (len <= 125) {
    buf[1] = len;
    return 2;
  }
  if (len <= 65535) {
    buf[1] = 126;
    buf.writeUInt16BE(len, 2);
    return 4;
  }
  throw new Error("Payload too large");
}

function encodeWsFrame(opcode, payloadBuf) {
  if (Buffer.isBuffer(payloadBuf)) {
    const len = payloadBuf.length;
    if (len === 0) {
      const frame = Buffer.allocUnsafe(2);
      frame[0] = 0x80 | (opcode & 0x0f);
      frame[1] = 0;
      return frame;
    }
    const hdrLen = len <= 125 ? 2 : 4;
    if (len > 65535) throw new Error("Payload too large");
    const frame = Buffer.allocUnsafe(hdrLen + len);
    writeWsHeader(frame, opcode, len);
    payloadBuf.copy(frame, hdrLen);
    return frame;
  }
  const text = String(payloadBuf);
  const byteLen = Buffer.byteLength(text, "utf8");
  const hdrLen = byteLen <= 125 ? 2 : 4;
  if (byteLen > 65535) throw new Error("Payload too large");
  const frame = Buffer.allocUnsafe(hdrLen + byteLen);
  writeWsHeader(frame, opcode, byteLen);
  frame.write(text, hdrLen, byteLen, "utf8");
  return frame;
}

function encodeWsText(text) {
  const s = String(text);
  const byteLen = Buffer.byteLength(s, "utf8");
  const hdrLen = byteLen <= 125 ? 2 : 4;
  if (byteLen > 65535) throw new Error("Payload too large");
  const frame = Buffer.allocUnsafe(hdrLen + byteLen);
  writeWsHeader(frame, 0x1, byteLen);
  frame.write(s, hdrLen, byteLen, "utf8");
  return frame;
}

function createWsReader(onMessage, onClose) {
  let buf = EMPTY_BUF;
  let fragChunks = [];
  let fragOpcode = 0;
  return {
    push(chunk, sock) {
      buf = buf.length === 0 ? chunk : Buffer.concat([buf, chunk]);
      let readPos = 0;
      const totalLen = buf.length;
      while (totalLen - readPos >= 2) {
        const b0 = buf[readPos];
        const b1 = buf[readPos + 1];
        const fin = (b0 & 0x80) !== 0;
        const opcode = b0 & 0x0f;
        const masked = (b1 & 0x80) !== 0;
        let len = b1 & 0x7f;
        let offset = 2;
        if (len === 126) {
          if (totalLen - readPos < 4) break;
          len = buf.readUInt16BE(readPos + 2);
          offset = 4;
        } else if (len === 127) {
          if (totalLen - readPos < 10) break;
          len = Number(buf.readBigUInt64BE(readPos + 2));
          offset = 10;
        }
        const maskLen = masked ? 4 : 0;
        if (totalLen - readPos < offset + maskLen + len) break;

        const dataStart = readPos + offset + maskLen;
        let payload;
        if (masked) {
          const mStart = readPos + offset;
          const m0 = buf[mStart];
          const m1 = buf[mStart + 1];
          const m2 = buf[mStart + 2];
          const m3 = buf[mStart + 3];
          payload = Buffer.allocUnsafe(len);
          for (let i = 0; i < len; i++) {
            const m = i & 3;
            const maskByte = m === 0 ? m0 : (m === 1 ? m1 : (m === 2 ? m2 : m3));
            payload[i] = buf[dataStart + i] ^ maskByte;
          }
        } else {
          payload = buf.subarray(dataStart, dataStart + len);
        }
        readPos = dataStart + len;

        if (opcode === 0x8) {
          try { sock.write(encodeWsFrame(0x8, EMPTY_BUF)); } catch {}
          sock.end();
          onClose();
          return;
        }
        if (opcode === 0x9) {
          try { sock.write(encodeWsFrame(0xa, payload)); } catch {}
          continue;
        }
        if (opcode === 0xa) {
          continue;
        }
        if (opcode === 0x1 || opcode === 0x2) {
          if (fin) {
            fragChunks = [];
            fragOpcode = 0;
            onMessage(payload.toString("utf8"));
          } else {
            fragOpcode = opcode;
            fragChunks = [payload];
          }
        } else if (opcode === 0x0 && fragOpcode !== 0) {
          fragChunks.push(payload);
          if (fin) {
            const full = Buffer.concat(fragChunks);
            fragChunks = [];
            fragOpcode = 0;
            onMessage(full.toString("utf8"));
          }
        }
      }
      if (readPos >= totalLen) {
        buf = EMPTY_BUF;
      } else if (readPos > 0) {
        buf = buf.subarray(readPos);
      }
    }
  };
}

function sanitizeStyle(input) {
  if (!input || typeof input !== "object") return null;
  const s = input.type === "style" && input.style ? input.style : input;
  const theme = VALID_THEMES.has(s.theme) ? s.theme : currentStyle.theme;
  const scale = Number.isFinite(Number(s.scale)) ? Math.max(50, Math.min(200, Math.round(Number(s.scale)))) : currentStyle.scale;
  const fontSize = Number.isFinite(Number(s.fontSize)) ? Math.max(36, Math.min(140, Math.round(Number(s.fontSize)))) : currentStyle.fontSize;
  const bgAlpha = Number.isFinite(Number(s.bgAlpha)) ? Math.max(-1, Math.min(95, Math.round(Number(s.bgAlpha)))) : currentStyle.bgAlpha;
  const customColor = typeof s.customColor === "string" && /^#[0-9a-fA-F]{6}$/.test(s.customColor) ? s.customColor : currentStyle.customColor;
  const midBpm = Number.isFinite(Number(s.midBpm)) ? Math.max(70, Math.min(135, Math.round(Number(s.midBpm)))) : currentStyle.midBpm;
  const rawHigh = Number.isFinite(Number(s.highBpm)) ? Math.max(80, Math.min(180, Math.round(Number(s.highBpm)))) : currentStyle.highBpm;
  const highBpm = Math.max(midBpm + 5, rawHigh);
  return {
    theme,
    scale,
    fontSize,
    bgAlpha,
    zoneColor: typeof s.zoneColor === "boolean" ? s.zoneColor : currentStyle.zoneColor,
    customColor,
    midBpm,
    highBpm,
    showHeart: typeof s.showHeart === "boolean" ? s.showHeart : currentStyle.showHeart,
    showEcg: typeof s.showEcg === "boolean" ? s.showEcg : currentStyle.showEcg,
    showUnit: typeof s.showUnit === "boolean" ? s.showUnit : currentStyle.showUnit,
    showMeta: typeof s.showMeta === "boolean" ? s.showMeta : currentStyle.showMeta
  };
}

function loadPersistedStyle() {
  try {
    if (!fs.existsSync(STYLE_CONFIG_FILE)) return;
    const raw = JSON.parse(fs.readFileSync(STYLE_CONFIG_FILE, "utf8"));
    const clean = sanitizeStyle(raw);
    if (clean) currentStyle = clean;
  } catch (err) {
    console.warn(`[STYLE-CFG] Load failed: ${err.message}`);
  }
}

function savePersistedStyle() {
  cancelPendingAsyncSave("style");
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    fs.writeFileSync(STYLE_CONFIG_FILE, JSON.stringify(currentStyle, null, 2), "utf8");
  } catch (err) {
    console.warn(`[STYLE-CFG] Save failed: ${err.message}`);
  }
}

function scheduleStyleSave() {
  scheduleAsyncSave("style", STYLE_CONFIG_FILE, () => JSON.stringify(currentStyle, null, 2));
}

loadPersistedStyle();

const MAX_WS_BACKPRESSURE = 524288;
function writeWsFrame(set, sock, frame) {
  if (sock.destroyed || !sock.writable || sock.writableLength > MAX_WS_BACKPRESSURE) {
    set.delete(sock);
    if (sock.writableLength > MAX_WS_BACKPRESSURE) {
      try { sock.destroy(); } catch {}
    }
    return false;
  }
  sock.write(frame);
  return true;
}

let currentSnapshotJson = JSON.stringify(current);
let currentSnapshotWsFrame = null;
let currentSnapshotSseFrame = null;

function refreshSnapshotSerialization() {
  currentSnapshotJson = JSON.stringify(current);
  currentSnapshotWsFrame = null;
  currentSnapshotSseFrame = null;
}

function getSnapshotWsFrame() {
  if (!currentSnapshotWsFrame) {
    currentSnapshotWsFrame = encodeWsText(currentSnapshotJson);
  }
  return currentSnapshotWsFrame;
}

function getSnapshotSseFrame() {
  if (!currentSnapshotSseFrame) {
    currentSnapshotSseFrame = `data: ${currentSnapshotJson}\n\n`;
  }
  return currentSnapshotSseFrame;
}

function broadcastSnapshot() {
  refreshSnapshotSerialization();
  if (wsViewers.size > 0) {
    const wsFrame = getSnapshotWsFrame();
    for (const sock of wsViewers) {
      writeWsFrame(wsViewers, sock, wsFrame);
    }
  }
  if (sseClients.size > 0) {
    const sseFrame = getSnapshotSseFrame();
    for (const res of sseClients) {
      if (!res.destroyed && !res.writableEnded) res.write(sseFrame);
      else sseClients.delete(res);
    }
  }
  if (waitResolvers.size > 0) {
    for (const resolve of [...waitResolvers]) {
      resolve(current);
    }
  }
}

function broadcastStyle(excludeSocket = null) {
  if (wsViewers.size === 0 && wsPhoneRelays.size === 0) return;
  const frame = encodeWsText(JSON.stringify({ type: "style", style: currentStyle }));
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    writeWsFrame(wsViewers, sock, frame);
  }
  for (const sock of wsPhoneRelays) {
    if (sock === excludeSocket) continue;
    writeWsFrame(wsPhoneRelays, sock, frame);
  }
}

function broadcastCamConfig(slot = "main", excludeSocket = null) {
  const s = sanitizeCamSlot(slot);
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    const role = sock._wsRole;
    if (role === "cam" || role === "stage" || role === "overlay" || role === "all") {
      if (!frame) frame = encodeWsText(JSON.stringify({ type: "cam_config", slot: s, config: getCamConfig(s) }));
      writeWsFrame(wsViewers, sock, frame);
    }
  }
}

function broadcastGearConfig(excludeSocket = null) {
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    const role = sock._wsRole;
    if (role === "gear" || role === "stage" || role === "overlay" || role === "all") {
      if (!frame) frame = encodeWsText(JSON.stringify({ type: "gear_config", config: currentGearConfig }));
      writeWsFrame(wsViewers, sock, frame);
    }
  }
}

function broadcastStageConfig(excludeSocket = null) {
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    const role = sock._wsRole;
    if (role === "stage" || role === "overlay" || role === "all") {
      if (!frame) frame = encodeWsText(JSON.stringify({ type: "stage_config", config: currentStageConfig }));
      writeWsFrame(wsViewers, sock, frame);
    }
  }
}

function broadcastNativeOverlayStatus() {
  if (typeof nativeOverlayMgr === "undefined" || !nativeOverlayMgr) return;
  let frame = null;
  for (const sock of wsViewers) {
    const role = sock._wsRole;
    if (role === "stage" || role === "overlay" || role === "all") {
      if (!frame) frame = encodeWsText(JSON.stringify({ type: "native_overlay_status", status: nativeOverlayMgr.getStatus() }));
      writeWsFrame(wsViewers, sock, frame);
    }
  }
}

function broadcastViewerJson(obj, excludeSocket = null) {
  const t = obj && typeof obj.type === "string" ? obj.type : "";
  const isInputFrame = t.startsWith("input_");
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    const role = sock._wsRole || "all";
    if (role === "pulse") continue;
    let match = false;
    if (isInputFrame) {
      if (role === "cam") match = !!sock._wantsCamInputPulse;
      else if (role === "gear") match = t === "input_status" || t === "input_event";
      else match = true;
    } else {
      match = role === "stage" || role === "overlay" || role === "all";
    }
    if (!match) continue;
    if (!frame) frame = encodeWsText(JSON.stringify(obj));
    writeWsFrame(wsViewers, sock, frame);
  }
}

const nativeOverlayMgr = createNativeOverlayManager({
  binaryPath: SUITE_OVERLAY_BIN,
  portProvider: () => server.address()?.port || PORT,
  onStatusChange: () => broadcastNativeOverlayStatus(),
});

const inputHub = createInputHub({
  historyDir: HISTORY_DIR,
  agentBinaryPath: RAWINPUT_AGENT_BIN,
  broadcastViewerJson,
  autoSpawnAgent: AUTO_SPAWN_INPUT_AGENT,
});

const presetSanitizers = {
  stage: (r) => (r && typeof r === "object" ? sanitizeStageConfig(r, DEFAULT_STAGE_CONFIG) : null),
  cam: (slot, r) => (r && typeof r === "object" ? sanitizeCamConfig(r, defaultCamConfigForSlot(slot)) : null),
  input: (r) => (r && typeof r === "object" ? sanitizeInputConfig(r, DEFAULT_INPUT_CONFIG) : null),
  gear: (r) => (r && typeof r === "object" ? sanitizeGearConfig(r, DEFAULT_GEAR_CONFIG) : null),
  style: (r) => (r && typeof r === "object" ? sanitizeStyle(r) : null),
};

let stagePresetStore = { version: 1, activePresetId: "", presets: [] };

function captureCurrentPresetSnapshot() {
  return JSON.parse(
    JSON.stringify({
      stage: sanitizeStageConfig(currentStageConfig, DEFAULT_STAGE_CONFIG),
      camMain: sanitizeCamConfig(getCamConfig("main"), defaultCamConfigForSlot("main")),
      camHand: sanitizeCamConfig(getCamConfig("hand"), defaultCamConfigForSlot("hand")),
      input: sanitizeInputConfig(inputHub.getConfig(), DEFAULT_INPUT_CONFIG),
      gear: sanitizeGearConfig(currentGearConfig, DEFAULT_GEAR_CONFIG),
      style: sanitizeStyle(currentStyle),
    })
  );
}

function loadStagePresets() {
  try {
    if (!fs.existsSync(STAGE_PRESETS_FILE)) return;
    const raw = JSON.parse(fs.readFileSync(STAGE_PRESETS_FILE, "utf8"));
    stagePresetStore = sanitizeStagePresetStore(raw, presetSanitizers);
  } catch (err) {
    console.warn(`[STAGE-PRESETS] Load failed: ${err.message}`);
  }
}

function saveStagePresets() {
  const tmpPath = `${STAGE_PRESETS_FILE}.tmp`;
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    fs.writeFileSync(tmpPath, JSON.stringify(stagePresetStore, null, 2), "utf8");
    fs.renameSync(tmpPath, STAGE_PRESETS_FILE);
  } catch (err) {
    try { fs.unlinkSync(tmpPath); } catch {}
    console.warn(`[STAGE-PRESETS] Save failed: ${err.message}`);
  }
}

function broadcastStagePresets(excludeSocket = null) {
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    const role = sock._wsRole;
    if (role === "stage" || role === "overlay" || role === "all") {
      if (!frame) frame = encodeWsText(JSON.stringify({ type: "stage_presets", store: stagePresetStore }));
      writeWsFrame(wsViewers, sock, frame);
    }
  }
}

loadStagePresets();

function applyIncomingSnapshot(data) {
  if (!data || typeof data !== "object") return;
  const bpm = typeof data.bpm === "number" ? data.bpm : (typeof data.heart_rate === "number" ? data.heart_rate : 0);
  current = {
    ...current,
    ...data,
    bpm,
    heart_rate: bpm,
    seq: current.seq + 1,
    ts: Date.now()
  };
  if (!current.mock && !current.stale && bpm > 0) {
    appendHistorySample(current.ts, bpm);
  }
  broadcastSnapshot();
}

const assetCache = new Map();

function getCachedAsset(assetName) {
  const assetPath = path.join(ASSETS_DIR, assetName);
  try {
    const stat = fs.statSync(assetPath);
    if (!stat.isFile()) return null;
    const prev = assetCache.get(assetName);
    if (prev && prev.mtimeMs === stat.mtimeMs && prev.size === stat.size) {
      return prev;
    }
    const data = fs.readFileSync(assetPath);
    const etag = `"${stat.size.toString(16)}-${Math.trunc(stat.mtimeMs).toString(16)}"`;
    const entry = { data, etag, mtimeMs: stat.mtimeMs, size: stat.size };
    assetCache.set(assetName, entry);
    return entry;
  } catch {
    assetCache.delete(assetName);
    return null;
  }
}

let mockTimer = null;
let mockTick = 0;
function setMockEnabled(enabled, fixedBpm = null) {
  if (mockTimer) {
    clearInterval(mockTimer);
    mockTimer = null;
  }
  if (!enabled) {
    if (current.mock) {
      current = {
        ...current,
        bpm: 0,
        heart_rate: 0,
        connected: false,
        stale: true,
        mock: false,
        device: "等待手机反向推流...",
        seq: current.seq + 1,
        ts: Date.now()
      };
      broadcastSnapshot();
    }
    return;
  }
  const emit = () => {
    const bpm = fixedBpm ?? Math.round(94 + 20 * Math.sin(mockTick * 0.25) + 6 * Math.cos(mockTick * 0.09));
    mockTick++;
    applyIncomingSnapshot({
      bpm,
      sensor_contact: true,
      connected: true,
      stale: false,
      mock: true,
      ble_state: "CONNECTED",
      device: "本地演示模式",
      rr_ms: [Math.round(60000 / Math.max(40, bpm))]
    });
  };
  emit();
  mockTimer = setInterval(emit, 1000);
}

if (DEMO_ON_START) {
  setMockEnabled(true);
}

function readJsonBody(req, maxBytes = 262144) {
  return new Promise((resolve) => {
    const chunks = [];
    let total = 0;
    req.on("data", (c) => {
      total += c.length;
      if (total <= maxBytes) chunks.push(c);
    });
    req.on("end", () => {
      try {
        resolve(JSON.parse(Buffer.concat(chunks).toString("utf8") || "{}"));
      } catch {
        resolve(null);
      }
    });
    req.on("error", () => resolve(null));
  });
}

const htmlTemplateCache = new Map();
function getCachedHtmlTemplate(filePath) {
  const now = Date.now();
  const cached = htmlTemplateCache.get(filePath);
  if (cached && now - cached.checkedAt < 1000) {
    return cached.html;
  }
  try {
    const stat = fs.statSync(filePath);
    if (cached && cached.mtimeMs === stat.mtimeMs) {
      cached.checkedAt = now;
      return cached.html;
    }
    const html = fs.readFileSync(filePath, "utf8");
    htmlTemplateCache.set(filePath, { html, mtimeMs: stat.mtimeMs, checkedAt: now });
    return html;
  } catch {
    return null;
  }
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, `http://${req.headers.host || "127.0.0.1"}`);
  res.setHeader("Access-Control-Allow-Origin", "*");
  res.setHeader("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
  res.setHeader("Access-Control-Allow-Headers", "Content-Type");

  if (req.method === "OPTIONS") {
    res.writeHead(204);
    res.end();
    return;
  }

  if (url.pathname === "/favicon.ico" || url.pathname === "/favicon.svg") {
    const assetName = url.pathname === "/favicon.ico" ? "favicon.ico" : "logo-stage.svg";
    const cached = getCachedAsset(assetName);
    if (cached) {
      const contentType = assetName.endsWith(".ico") ? "image/x-icon" : "image/svg+xml; charset=utf-8";
      if (req.headers["if-none-match"] === cached.etag) {
        res.writeHead(304, { ETag: cached.etag, "Cache-Control": "public, max-age=3600" });
        res.end();
        return;
      }
      res.writeHead(200, {
        "Content-Type": contentType,
        "Content-Length": cached.data.length,
        ETag: cached.etag,
        "Cache-Control": "public, max-age=3600",
      });
      res.end(req.method === "HEAD" ? "" : cached.data);
      return;
    }
  }

  if (url.pathname.startsWith("/assets/")) {
    const assetName = url.pathname.slice("/assets/".length);
    if (/^[a-z0-9_-]+\.(?:png|svg|ico)$/i.test(assetName)) {
      const cached = getCachedAsset(assetName);
      if (cached) {
        const low = assetName.toLowerCase();
        const contentType = low.endsWith(".svg")
          ? "image/svg+xml; charset=utf-8"
          : (low.endsWith(".ico") ? "image/x-icon" : "image/png");
        if (req.headers["if-none-match"] === cached.etag) {
          res.writeHead(304, {
            ETag: cached.etag,
            "Cache-Control": "public, max-age=3600",
          });
          res.end();
          return;
        }
        res.writeHead(200, {
          "Content-Type": contentType,
          "Content-Length": cached.data.length,
          ETag: cached.etag,
          "Cache-Control": "public, max-age=3600",
        });
        res.end(req.method === "HEAD" ? "" : cached.data);
        return;
      }
    }
    res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
    res.end("asset not found");
    return;
  }

  if (url.pathname === "/cam" || url.pathname === "/cam.html") {
    const baseHtml = getCachedHtmlTemplate(CAM_HTML_PATH);
    if (baseHtml === null) {
      res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
      res.end("cam.html not found");
      return;
    }
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache, no-store, must-revalidate" });
    if (req.method === "HEAD") {
      res.end("");
      return;
    }
    const camSlot = sanitizeCamSlot(url.searchParams.get("slot"));
    const camCfg = getCamConfig(camSlot);
    const camCfgScript =
      `<script>window.__CAM_SLOT__=${JSON.stringify(camSlot)};` +
      `window.__CAM_CONFIG__=${JSON.stringify(camCfg).replace(/</g, "\\u003c")};` +
      `window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};` +
      `window.__PULSE_STYLE__=${JSON.stringify(currentStyle).replace(/</g, "\\u003c")};</script>`;
    res.end(baseHtml.replace("<!--CAM_CONFIG-->", camCfgScript));
    return;
  }

  if (url.pathname === "/gear" || url.pathname === "/gear.html") {
    const baseHtml = getCachedHtmlTemplate(GEAR_HTML_PATH);
    if (baseHtml === null) {
      res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
      res.end("gear.html not found");
      return;
    }
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache, no-store, must-revalidate" });
    if (req.method === "HEAD") {
      res.end("");
      return;
    }
    const gearBoot =
      `<script>window.__GEAR_CONFIG__=${JSON.stringify(currentGearConfig).replace(/</g, "\\u003c")};` +
      `window.__INPUT_STATUS__=${JSON.stringify(inputHub.getStatusSnapshot()).replace(/</g, "\\u003c")};` +
      `window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};` +
      `window.__PULSE_STYLE__=${JSON.stringify(currentStyle).replace(/</g, "\\u003c")};</script>`;
    res.end(baseHtml.replace("<!--GEAR_CONFIG-->", gearBoot));
    return;
  }

  if (url.pathname === "/stage" || url.pathname === "/stage.html") {
    const baseHtml = getCachedHtmlTemplate(STAGE_HTML_PATH);
    if (baseHtml === null) {
      res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
      res.end("stage.html not found");
      return;
    }
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache, no-store, must-revalidate" });
    if (req.method === "HEAD") {
      res.end("");
      return;
    }
    const stageBoot =
      `<script>window.__STAGE_CONFIG__=${JSON.stringify(currentStageConfig).replace(/</g, "\\u003c")};` +
      `window.__GEAR_CONFIG__=${JSON.stringify(currentGearConfig).replace(/</g, "\\u003c")};` +
      `window.__CAM_SLOTS__=${JSON.stringify({ main: getCamConfig("main"), hand: getCamConfig("hand") }).replace(/</g, "\\u003c")};` +
      `window.__INPUT_CONFIG__=${JSON.stringify(inputHub.getConfig()).replace(/</g, "\\u003c")};` +
      `window.__NATIVE_OVERLAY_STATUS__=${JSON.stringify(nativeOverlayMgr.getStatus()).replace(/</g, "\\u003c")};` +
      `window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};` +
      `window.__PULSE_STYLE__=${JSON.stringify(currentStyle).replace(/</g, "\\u003c")};</script>`;
    const presetsBoot = `<script>window.__STAGE_PRESETS__=${JSON.stringify(stagePresetStore).replace(/</g, "\\u003c")};</script>`;
    res.end(baseHtml.replace("<!--STAGE_CONFIG-->", presetsBoot + stageBoot));
    return;
  }

  if (url.pathname === "/input" || url.pathname === "/input.html") {
    const baseHtml = getCachedHtmlTemplate(INPUT_HTML_PATH);
    if (baseHtml === null) {
      res.writeHead(404, { "Content-Type": "text/plain; charset=utf-8" });
      res.end("input.html not found");
      return;
    }
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache, no-store, must-revalidate" });
    if (req.method === "HEAD") {
      res.end("");
      return;
    }
    const inputBoot =
      `<script>window.__INPUT_CONFIG__=${JSON.stringify(inputHub.getConfig()).replace(/</g, "\\u003c")};` +
      `window.__INPUT_STATUS__=${JSON.stringify(inputHub.getStatusSnapshot()).replace(/</g, "\\u003c")};` +
      `window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};` +
      `window.__PULSE_STYLE__=${JSON.stringify(currentStyle).replace(/</g, "\\u003c")};</script>`;
    res.end(baseHtml.replace("<!--INPUT_CONFIG-->", inputBoot));
    return;
  }

  if (url.pathname === "/" || url.pathname === "/obs" || url.pathname === "/index.html") {
    const baseHtml = getCachedHtmlTemplate(HTML_PATH) || "";
    const host = req.headers.host || `127.0.0.1:${PORT}`;
    const cfg = `<script>window.__PULSE_CONFIG__={host:"${host}",wsUrl:"ws://${host}/ws?role=pulse",sseUrl:"/events",pollUrl:"/heartrate",jsonpUrl:"/heartrate.js",camUrl:"/cam",inputUrl:"/input"};</script>`;
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache, no-store, must-revalidate" });
    res.end(baseHtml.replace("<!--PULSE_CONFIG-->", cfg));
    return;
  }

  if (url.pathname === "/heartrate" || url.pathname === "/api/hr") {
    const wait = url.searchParams.get("wait");
    const afterRaw = url.searchParams.get("after");
    const afterSeq = afterRaw !== null ? Number(afterRaw) : NaN;
    if (wait === "1" || wait === "true") {
      if (Number.isFinite(afterSeq) && afterSeq >= 0 && current.seq > afterSeq) {
        res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
        res.end(currentSnapshotJson);
        return;
      }
      let settled = false;
      let onUpdate = null;
      const timer = setTimeout(() => {
        if (settled) return;
        settled = true;
        if (onUpdate) waitResolvers.delete(onUpdate);
        res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
        res.end(currentSnapshotJson);
      }, 20000);
      onUpdate = (snap) => {
        if (settled) return;
        if (Number.isFinite(afterSeq) && afterSeq >= 0 && snap.seq <= afterSeq) return;
        settled = true;
        clearTimeout(timer);
        waitResolvers.delete(onUpdate);
        res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
        res.end(currentSnapshotJson);
      };
      waitResolvers.add(onUpdate);
      req.on("close", () => {
        settled = true;
        clearTimeout(timer);
        waitResolvers.delete(onUpdate);
      });
      return;
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
    res.end(currentSnapshotJson);
    return;
  }

  if (url.pathname === "/json") {
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify({ bpm: current.bpm, measured_at: new Date(current.ts).toISOString() }));
    return;
  }

  if (url.pathname === "/heartrate.js") {
    const rawCb = url.searchParams.get("callback") || "";
    const cb = /^[A-Za-z0-9_.]{1,64}$/.test(rawCb) ? rawCb : "__pulseJsonp";
    res.writeHead(200, { "Content-Type": "application/javascript; charset=utf-8" });
    res.end(`window["${cb}"]&&window["${cb}"](${currentSnapshotJson});`);
    return;
  }

  if (url.pathname === "/events") {
    res.writeHead(200, {
      "Content-Type": "text/event-stream; charset=utf-8",
      "Cache-Control": "no-cache, no-store",
      Connection: "keep-alive"
    });
    res.write(getSnapshotSseFrame());
    sseClients.add(res);
    const keepalive = setInterval(() => {
      if (!res.destroyed && !res.writableEnded) res.write(": keepalive\n\n");
    }, 8000);
    req.on("close", () => {
      clearInterval(keepalive);
      sseClients.delete(res);
    });
    return;
  }

  if (url.pathname === "/api/push" && req.method === "POST") {
    const body = await readJsonBody(req);
    if (!body) {
      res.writeHead(400, { "Content-Type": "application/json; charset=utf-8" });
      res.end(JSON.stringify({ ok: false, error: "Invalid JSON" }));
      return;
    }
    const snap = body.type === "snapshot" && body.data ? body.data : body;
    console.log(`[HTTP PUSH] from ${req.socket.remoteAddress} bpm=${snap.bpm}`);
    setMockEnabled(false);
    applyIncomingSnapshot(snap);
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify({ ok: true, seq: current.seq, style: currentStyle }));
    return;
  }

  if (url.pathname === "/api/style") {
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      const next = sanitizeStyle(body);
      if (next) {
        currentStyle = next;
        savePersistedStyle();
        broadcastStyle();
      }
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify(currentStyle));
    return;
  }

  if (url.pathname === "/api/cam-config") {
    let slot = sanitizeCamSlot(url.searchParams.get("slot"));
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      if (body && typeof body.slot === "string") slot = sanitizeCamSlot(body.slot);
      const next = sanitizeCamConfig(body, getCamConfig(slot));
      if (next) {
        camConfigs.set(slot, next);
        saveCamConfig(slot);
        broadcastCamConfig(slot);
      }
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(getCamConfig(slot)));
    return;
  }

  if (url.pathname === "/api/gear-config") {
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      const next = sanitizeGearConfig(body, currentGearConfig);
      if (next) {
        currentGearConfig = next;
        saveGearConfig();
        broadcastGearConfig();
      }
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(currentGearConfig));
    return;
  }

  if (url.pathname === "/api/stage-config") {
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      const next = sanitizeStageConfig(body, currentStageConfig);
      if (next) {
        currentStageConfig = next;
        saveStageConfig();
        broadcastStageConfig();
      }
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(currentStageConfig));
    return;
  }

  if (url.pathname === "/api/stage-presets" && req.method === "GET") {
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ ok: true, ...stagePresetStore }));
    return;
  }

  if ((url.pathname === "/api/stage-presets/save" || url.pathname === "/api/stage-presets") && req.method === "POST") {
    const body = await readJsonBody(req);
    if (!body || typeof body !== "object") {
      res.writeHead(400, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
      res.end(JSON.stringify({ ok: false, error: "Invalid JSON" }));
      return;
    }
    const targetId = sanitizePresetId(body.id);
    const now = Date.now();
    const rawSnap = body.snapshot && typeof body.snapshot === "object" ? body.snapshot : captureCurrentPresetSnapshot();
    const cleanSnap = sanitizeStagePresetStore(
      { presets: [{ id: targetId || "tmp", name: "tmp", snapshot: rawSnap }] },
      presetSanitizers
    ).presets[0]?.snapshot || captureCurrentPresetSnapshot();

    let savedPreset = targetId ? stagePresetStore.presets.find((p) => p.id === targetId) : null;
    if (savedPreset) {
      if (typeof body.name === "string" && body.name.trim()) {
        savedPreset.name = sanitizePresetName(body.name, savedPreset.name);
      }
      savedPreset.snapshot = cleanSnap;
      savedPreset.updatedAt = now;
    } else {
      if (stagePresetStore.presets.length >= MAX_STAGE_PRESETS) {
        res.writeHead(400, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
        res.end(JSON.stringify({ ok: false, error: `预设数量已达上限 (${MAX_STAGE_PRESETS})` }));
        return;
      }
      let newId = targetId || `preset-${now.toString(36)}-${crypto.randomBytes(2).toString("hex")}`;
      if (stagePresetStore.presets.some((p) => p.id === newId)) {
        newId = `preset-${now.toString(36)}-${crypto.randomBytes(2).toString("hex")}`;
      }
      const defaultName = `方案 ${stagePresetStore.presets.length + 1}`;
      savedPreset = {
        id: newId,
        name: sanitizePresetName(body.name, defaultName),
        createdAt: now,
        updatedAt: now,
        snapshot: cleanSnap,
      };
      stagePresetStore.presets.unshift(savedPreset);
    }
    stagePresetStore.activePresetId = savedPreset.id;
    saveStagePresets();
    broadcastStagePresets();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ ok: true, preset: savedPreset, ...stagePresetStore }));
    return;
  }

  if (url.pathname === "/api/stage-presets/apply" && req.method === "POST") {
    const body = await readJsonBody(req);
    const id = sanitizePresetId(body?.id);
    const preset = id ? stagePresetStore.presets.find((p) => p.id === id) : null;
    if (!preset) {
      res.writeHead(404, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
      res.end(JSON.stringify({ ok: false, error: "预设不存在" }));
      return;
    }
    const snap = preset.snapshot || {};
    if (snap.stage) {
      const nextStage = sanitizeStageConfig({ ...snap.stage, editorId: "" }, currentStageConfig);
      if (nextStage) {
        currentStageConfig = nextStage;
        saveStageConfig();
        broadcastStageConfig();
      }
    }
    if (snap.camMain) {
      const nextMain = sanitizeCamConfig({ ...snap.camMain, editorId: "" }, getCamConfig("main"));
      if (nextMain) {
        camConfigs.set("main", nextMain);
        saveCamConfig("main");
        broadcastCamConfig("main");
      }
    }
    if (snap.camHand) {
      const nextHand = sanitizeCamConfig({ ...snap.camHand, editorId: "" }, getCamConfig("hand"));
      if (nextHand) {
        camConfigs.set("hand", nextHand);
        saveCamConfig("hand");
        broadcastCamConfig("hand");
      }
    }
    if (snap.input) {
      inputHub.updateConfig({ ...snap.input, editorId: "" }, null);
    }
    if (snap.gear) {
      const nextGear = sanitizeGearConfig({ ...snap.gear, editorId: "" }, currentGearConfig);
      if (nextGear) {
        currentGearConfig = nextGear;
        saveGearConfig();
        broadcastGearConfig();
      }
    }
    if (snap.style) {
      const nextStyle = sanitizeStyle(snap.style);
      if (nextStyle) {
        currentStyle = nextStyle;
        savePersistedStyle();
        broadcastStyle();
      }
    }
    stagePresetStore.activePresetId = preset.id;
    saveStagePresets();
    broadcastStagePresets();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(
      JSON.stringify({
        ok: true,
        preset,
        applied: {
          stage: currentStageConfig,
          camMain: getCamConfig("main"),
          camHand: getCamConfig("hand"),
          input: inputHub.getConfig(),
          gear: currentGearConfig,
          style: currentStyle,
        },
        ...stagePresetStore,
      })
    );
    return;
  }

  if (url.pathname === "/api/stage-presets/rename" && req.method === "POST") {
    const body = await readJsonBody(req);
    const id = sanitizePresetId(body?.id);
    const preset = id ? stagePresetStore.presets.find((p) => p.id === id) : null;
    if (!preset) {
      res.writeHead(404, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
      res.end(JSON.stringify({ ok: false, error: "预设不存在" }));
      return;
    }
    preset.name = sanitizePresetName(body?.name, preset.name);
    preset.updatedAt = Date.now();
    saveStagePresets();
    broadcastStagePresets();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ ok: true, preset, ...stagePresetStore }));
    return;
  }

  if (url.pathname === "/api/stage-presets/delete" && req.method === "POST") {
    const body = await readJsonBody(req);
    const id = sanitizePresetId(body?.id);
    const before = stagePresetStore.presets.length;
    stagePresetStore.presets = stagePresetStore.presets.filter((p) => p.id !== id);
    if (stagePresetStore.presets.length === before) {
      res.writeHead(404, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
      res.end(JSON.stringify({ ok: false, error: "预设不存在" }));
      return;
    }
    if (stagePresetStore.activePresetId === id) {
      stagePresetStore.activePresetId = "";
    }
    saveStagePresets();
    broadcastStagePresets();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ ok: true, ...stagePresetStore }));
    return;
  }

  if (url.pathname === "/api/stage-presets/import" && req.method === "POST") {
    const body = await readJsonBody(req);
    if (!body || typeof body !== "object") {
      res.writeHead(400, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
      res.end(JSON.stringify({ ok: false, error: "Invalid JSON" }));
      return;
    }
    const clean = sanitizeStagePresetStore(body, presetSanitizers);
    const byId = new Map(stagePresetStore.presets.map((p) => [p.id, p]));
    for (const p of clean.presets) {
      byId.set(p.id, p);
    }
    stagePresetStore.presets = Array.from(byId.values()).slice(0, MAX_STAGE_PRESETS);
    if (clean.activePresetId && stagePresetStore.presets.some((p) => p.id === clean.activePresetId)) {
      stagePresetStore.activePresetId = clean.activePresetId;
    }
    saveStagePresets();
    broadcastStagePresets();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ ok: true, ...stagePresetStore }));
    return;
  }

  if (url.pathname === "/api/native-overlay/status") {
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(nativeOverlayMgr.getStatus()));
    return;
  }

  if (url.pathname === "/api/native-overlay/start" && req.method === "POST") {
    const body = (await readJsonBody(req)) || {};
    const status = nativeOverlayMgr.start({
      module: typeof body.module === "string" ? body.module : "composite",
      slot: typeof body.slot === "string" ? body.slot : "main",
      width: body.width ?? currentStageConfig.canvasW,
      height: body.height ?? currentStageConfig.canvasH,
      edit: typeof body.edit === "boolean" ? body.edit : currentStageConfig.editMode,
    });
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(status));
    return;
  }

  if (url.pathname === "/api/native-overlay/stop" && req.method === "POST") {
    const status = nativeOverlayMgr.stop();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(status));
    return;
  }

  if (url.pathname === "/api/native-overlay/toggle-edit" && req.method === "POST") {
    const body = (await readJsonBody(req)) || {};
    const nextEdit = typeof body.editMode === "boolean" ? body.editMode : !currentStageConfig.editMode;
    currentStageConfig = sanitizeStageConfig({ ...currentStageConfig, editMode: nextEdit }, currentStageConfig);
    saveStageConfig();
    broadcastStageConfig();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ editMode: currentStageConfig.editMode, stage: currentStageConfig, overlay: nativeOverlayMgr.getStatus() }));
    return;
  }

  if (url.pathname === "/api/input-config") {
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      inputHub.updateConfig(body);
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(inputHub.getConfig()));
    return;
  }

  if (url.pathname === "/api/input-status") {
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify(inputHub.getStatusSnapshot()));
    return;
  }

  if (url.pathname === "/api/input-event") {
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      let handled = false;
      if (Array.isArray(body?.events)) {
        for (const ev of body.events) {
          handled = inputHub.handleAgentPayload(ev, "http") || handled;
        }
      } else {
        handled = inputHub.handleAgentPayload(body, "http");
      }
      res.writeHead(handled ? 200 : 400, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
      res.end(JSON.stringify({ ok: handled, status: inputHub.getStatusSnapshot() }));
      return;
    }
    res.writeHead(405, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify({ ok: false, error: "Method Not Allowed" }));
    return;
  }

  if (url.pathname === "/api/history") {
    if (req.method === "DELETE") {
      historyEpoch++;
      historyPoints = [];
      pendingHistoryRows = [];
      diskRowCount = 0;
      invalidateHistoryCache();
      try { if (fs.existsSync(HISTORY_FILE)) fs.unlinkSync(HISTORY_FILE); } catch {}
    }
    const range = url.searchParams.get("range") || "all";
    const endRaw = url.searchParams.get("end");
    const endMs = endRaw ? Number(endRaw) : null;
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(queryHistoryJsonCached(range, 420, Number.isFinite(endMs) ? endMs : null));
    return;
  }

  if (url.pathname === "/api/history/clear") {
    if (req.method === "POST" || req.method === "DELETE") {
      historyEpoch++;
      historyPoints = [];
      pendingHistoryRows = [];
      diskRowCount = 0;
      invalidateHistoryCache();
      try { if (fs.existsSync(HISTORY_FILE)) fs.unlinkSync(HISTORY_FILE); } catch {}
    }
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
    res.end(JSON.stringify({ ok: true }));
    return;
  }

  if (url.pathname === "/api/mock") {
    const enable = url.searchParams.get("enable");
    const bpm = url.searchParams.get("bpm") ? Number(url.searchParams.get("bpm")) : null;
    if (enable === "1" || enable === "true") setMockEnabled(true, Number.isFinite(bpm) ? bpm : null);
    else if (enable === "0" || enable === "false") setMockEnabled(false);
    else if (Number.isFinite(bpm)) setMockEnabled(true, bpm);
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify(current));
    return;
  }

  if (url.pathname === "/api/health") {
    const actualPort = server.address()?.port || PORT;
    const inputSnap = inputHub.getStatusSnapshot();
    res.writeHead(200, { "Content-Type": "application/json; charset=utf-8" });
    res.end(JSON.stringify({
      ok: true,
      port: actualPort,
      viewers: wsViewers.size + sseClients.size,
      phoneRelays: wsPhoneRelays.size,
      bpm: current.bpm,
      connected: current.connected,
      mock: current.mock,
      input: {
        agentConnected: inputSnap.agentConnected,
        mode: inputSnap.mode,
        desktop: inputSnap.desktop,
        eventCount: inputSnap.eventCount,
        kps: inputSnap.kps,
        apm: inputSnap.apm,
      },
      nativeOverlay: nativeOverlayMgr.getStatus(),
    }));
    return;
  }

  if (url.pathname === "/app-debug.apk" || url.pathname === "/download" || url.pathname === "/release.apk") {
    const useRelease = fs.existsSync(RELEASE_APK_PATH) && url.pathname !== "/app-debug.apk";
    const filePath = useRelease ? RELEASE_APK_PATH : (fs.existsSync(RELEASE_APK_PATH) ? RELEASE_APK_PATH : DEBUG_APK_PATH);
    if (!fs.existsSync(filePath)) {
      res.writeHead(404);
      res.end("APK not built");
      return;
    }
    console.log(`[APK DOWNLOAD] ${req.socket.remoteAddress} -> ${path.basename(filePath)}`);
    const stat = fs.statSync(filePath);
    const fname = path.basename(filePath).includes("release") ? "MiBandPulse-v1.3.0-release.apk" : "MiBandPulse-v1.3.0-debug.apk";
    res.writeHead(200, {
      "Content-Type": "application/vnd.android.package-archive",
      "Content-Length": stat.size,
      "Content-Disposition": `attachment; filename="${fname}"`,
      "Cache-Control": "no-store"
    });
    fs.createReadStream(filePath).pipe(res);
    return;
  }

  res.writeHead(404);
  res.end("Not Found");
});

server.on("upgrade", (req, socket) => {
  const key = req.headers["sec-websocket-key"];
  if (!key) {
    socket.destroy();
    return;
  }
  const url = new URL(req.url, `http://${req.headers.host || "127.0.0.1"}`);
  const accept = crypto
    .createHash("sha1")
    .update(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")
    .digest("base64");
  socket.write(
    "HTTP/1.1 101 Switching Protocols\r\n" +
      "Upgrade: websocket\r\n" +
      "Connection: Upgrade\r\n" +
      `Sec-WebSocket-Accept: ${accept}\r\n\r\n`
  );
  socket.setNoDelay(true);
  socket.setKeepAlive(true, 5000);

  if (url.pathname === "/ws-relay") {
    wsPhoneRelays.add(socket);
    console.log(`[WS-RELAY CONNECTED] phone=${socket.remoteAddress} total=${wsPhoneRelays.size}`);
    socket.write(encodeWsText(JSON.stringify({ type: "style", style: currentStyle })));
    const reader = createWsReader(
      (text) => {
        try {
          const msg = JSON.parse(text);
          if (msg.type === "style" && msg.style) {
            const next = sanitizeStyle(msg.style);
            if (next) {
              currentStyle = next;
              savePersistedStyle();
              broadcastStyle(socket);
            }
          } else if (msg.type === "snapshot" && msg.data) {
            setMockEnabled(false);
            applyIncomingSnapshot(msg.data);
          } else if (typeof msg.bpm === "number" || typeof msg.heart_rate === "number") {
            setMockEnabled(false);
            applyIncomingSnapshot(msg);
          }
        } catch {}
      },
      () => {
        wsPhoneRelays.delete(socket);
        console.log(`[WS-RELAY CLOSED] phone=${socket.remoteAddress} total=${wsPhoneRelays.size}`);
      }
    );
    socket.on("data", (chunk) => reader.push(chunk, socket));
    socket.on("close", () => wsPhoneRelays.delete(socket));
    socket.on("error", () => wsPhoneRelays.delete(socket));
    return;
  }

  if (url.pathname === "/ws-input") {
    inputHub.attachAgentSocket(socket, createWsReader);
    return;
  }

  const wsRole = url.searchParams.get("role") || "all";
  socket._wsRole = wsRole;
  socket._wantsCamInputPulse = url.searchParams.get("inputPulse") === "1";
  wsViewers.add(socket);
  socket.write(getSnapshotWsFrame());
  socket.write(encodeWsText(JSON.stringify({ type: "style", style: currentStyle })));
  if (wsRole === "cam") {
    const slot = sanitizeCamSlot(url.searchParams.get("slot"));
    socket.write(encodeWsText(JSON.stringify({ type: "cam_config", slot, config: getCamConfig(slot) })));
  } else if (wsRole === "stage" || wsRole === "overlay" || wsRole === "all") {
    socket.write(encodeWsText(JSON.stringify({ type: "cam_config", slot: "main", config: getCamConfig("main") })));
    socket.write(encodeWsText(JSON.stringify({ type: "cam_config", slot: "hand", config: getCamConfig("hand") })));
  }
  if (wsRole === "input" || wsRole === "stage" || wsRole === "overlay" || wsRole === "all") {
    for (const frameObj of inputHub.getInitialWsFrames()) {
      socket.write(encodeWsText(JSON.stringify(frameObj)));
    }
  } else if (wsRole === "gear") {
    socket.write(encodeWsText(JSON.stringify({ type: "input_status", status: inputHub.getStatusSnapshot() })));
  }
  if (wsRole === "gear" || wsRole === "stage" || wsRole === "overlay" || wsRole === "all") {
    socket.write(encodeWsText(JSON.stringify({ type: "gear_config", config: currentGearConfig })));
  }
  if (wsRole === "stage" || wsRole === "overlay" || wsRole === "all") {
    socket.write(encodeWsText(JSON.stringify({ type: "stage_config", config: currentStageConfig })));
    socket.write(encodeWsText(JSON.stringify({ type: "stage_presets", store: stagePresetStore })));
    socket.write(encodeWsText(JSON.stringify({ type: "native_overlay_status", status: nativeOverlayMgr.getStatus() })));
  }
  const reader = createWsReader(
    (text) => {
      try {
        const msg = JSON.parse(text);
        if (msg.type === "style" && msg.style) {
          const next = sanitizeStyle(msg.style);
          if (next) {
            currentStyle = next;
            scheduleStyleSave();
            broadcastStyle(socket);
          }
        } else if (msg.type === "cam_config" && msg.config) {
          const slot = sanitizeCamSlot(msg.slot || msg.config.slot);
          const next = sanitizeCamConfig(msg.config, getCamConfig(slot));
          if (next) {
            camConfigs.set(slot, next);
            scheduleCamConfigSave(slot);
            broadcastCamConfig(slot, socket);
          }
        } else if (msg.type === "input_config" && msg.config) {
          inputHub.updateConfig(msg.config, socket);
        } else if (msg.type === "gear_config" && msg.config) {
          const next = sanitizeGearConfig(msg.config, currentGearConfig);
          if (next) {
            currentGearConfig = next;
            scheduleGearConfigSave();
            broadcastGearConfig(socket);
          }
        } else if (msg.type === "stage_config" && msg.config) {
          const next = sanitizeStageConfig(msg.config, currentStageConfig);
          if (next) {
            currentStageConfig = next;
            scheduleStageConfigSave();
            broadcastStageConfig(socket);
          }
        } else if (msg.type === "input_event" || msg.type === "clear_all") {
          inputHub.handleAgentPayload(msg, "ws-test");
        } else if (msg.type === "music_state" || msg.type === "danmaku_event" || msg.type === "highlight_event") {
          broadcastViewerJson(msg, socket);
        } else if (msg.type === "command") {
          const frame = encodeWsText(JSON.stringify(msg));
          for (const p of wsPhoneRelays) {
            if (!p.destroyed) p.write(frame);
          }
        }
      } catch {}
    },
    () => wsViewers.delete(socket)
  );
  socket.on("data", (chunk) => reader.push(chunk, socket));
  socket.on("close", () => wsViewers.delete(socket));
  socket.on("error", () => wsViewers.delete(socket));
});

const IGNORED_IFACE_PATTERN = /(loopback|mihomo|clash|meta|wintun|wireguard|\btun\b|\btap\b|\bwg\d*\b|radmin|zerotier|tailscale|vethernet|hyper-v|wsl|vmware|vbox|virtualbox|bluetooth)/i;

function isVirtualOrProxyIp(ip) {
  if (!ip) return true;
  if (ip.startsWith("127.") || ip.startsWith("169.254.")) return true;
  // Clash / Mihomo fake-ip (198.18.0.0/15) & Radmin VPN (26.0.0.0/8)
  if (ip.startsWith("198.18.") || ip.startsWith("198.19.") || ip.startsWith("26.")) return true;
  if (/^100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7])\./.test(ip)) return true;
  return false;
}

function listPhysicalLanIps() {
  const ips = [];
  const nets = os.networkInterfaces();
  for (const name of Object.keys(nets)) {
    if (IGNORED_IFACE_PATTERN.test(name)) continue;
    for (const info of nets[name] || []) {
      if (info.family === "IPv4" && !info.internal && !isVirtualOrProxyIp(info.address)) {
        ips.push(info.address);
      }
    }
  }
  return ips;
}

function listLanIps() {
  const out = [];
  const nets = os.networkInterfaces();
  for (const name of Object.keys(nets)) {
    if (IGNORED_IFACE_PATTERN.test(name)) continue;
    for (const info of nets[name] || []) {
      if (info.family === "IPv4" && !info.internal && !isVirtualOrProxyIp(info.address)) {
        out.push(`${name}: ${info.address}`);
      }
    }
  }
  return out;
}

const DISCOVERY_PORT = Number(process.env.DISCOVERY_PORT || 3031);
let udpServer = null;

function startUdpDiscovery() {
  if (DISABLE_UDP_DISCOVERY || udpServer) return;
  udpServer = dgram.createSocket({ type: "udp4", reuseAddr: true });
  udpServer.on("message", (msg, rinfo) => {
    if (msg.toString("utf8").trim() === "MIBAND_DISCOVER") {
      const activePort = server.address()?.port || PORT;
      const payload = Buffer.from(JSON.stringify({ ok: true, port: activePort, ips: listPhysicalLanIps() }), "utf8");
      udpServer.send(payload, rinfo.port, rinfo.address, () => {});
    }
  });
  udpServer.on("error", (err) => {
    console.warn(`[UDP DISCOVERY WARN] port=${DISCOVERY_PORT} ${err.message}`);
  });
  udpServer.bind(DISCOVERY_PORT, "0.0.0.0", () => {
    console.log(`UDP Auto-Discovery listening on 0.0.0.0:${DISCOVERY_PORT} (for zero-config phone search)`);
  });
}

server.on("error", (err) => {
  if (err && err.code === "EADDRINUSE") {
    console.warn(`[SERVER] Port ${PORT} is already in use; assuming OBS Streamer Suite is already running.`);
    clearInterval(historyFlushTimer);
    if (typeof inputHub !== "undefined" && inputHub) {
      inputHub.stop();
    }
    if (typeof nativeOverlayMgr !== "undefined" && nativeOverlayMgr) {
      nativeOverlayMgr.stop();
    }
    process.exit(0);
  }
  console.error(`[SERVER ERROR] ${err?.message || err}`);
  clearInterval(historyFlushTimer);
  flushPersistedHistorySync();
  if (typeof inputHub !== "undefined" && inputHub) {
    inputHub.stop();
  }
  if (typeof nativeOverlayMgr !== "undefined" && nativeOverlayMgr) {
    nativeOverlayMgr.stop();
  }
  process.exit(1);
});

server.listen(PORT, "0.0.0.0", () => {
  startUdpDiscovery();
  inputHub.startChildAgentIfEnabled();
  if (currentStageConfig.autoLaunchNative && process.env.DISABLE_NATIVE_OVERLAY !== "1") {
    nativeOverlayMgr.start({
      module: "composite",
      slot: "main",
      width: currentStageConfig.canvasW,
      height: currentStageConfig.canvasH,
      edit: false,
    });
  }
  const actualPort = server.address()?.port || PORT;
  console.log(`OBS Streamer Suite Server running on port ${actualPort}`);
  console.log(`  Pulse Overlay (OBS):  http://127.0.0.1:${actualPort}/?obs=1`);
  console.log(`  Cam Frame     (OBS):  http://127.0.0.1:${actualPort}/cam?obs=1`);
  console.log(`  Handcam Frame (OBS):  http://127.0.0.1:${actualPort}/cam?slot=hand&obs=1`);
  console.log(`  Input Overlay (OBS):  http://127.0.0.1:${actualPort}/input?obs=1`);
  console.log(`  Gear Card     (OBS):  http://127.0.0.1:${actualPort}/gear?obs=1`);
  console.log(`  Douyin Stage  (Hub):  http://127.0.0.1:${actualPort}/stage`);
  console.log(`Local LAN IPs (enter in Phone App): ${listLanIps().join(" | ") || "127.0.0.1"}`);
});
