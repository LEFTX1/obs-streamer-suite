import http from "node:http";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import crypto from "node:crypto";
import dgram from "node:dgram";
import { execFile } from "node:child_process";
import { fileURLToPath } from "node:url";
import { createInputHub, DEFAULT_INPUT_CONFIG, sanitizeInputConfig, sanitizeProfile } from "./lib/input-hub.mjs";
import { createNativeOverlayManager } from "./lib/native-overlay-manager.mjs";
import { createObsSyncManager } from "./lib/obs-sync.mjs";
import { createHistoryStore } from "./lib/history-store.mjs";
import { createWsReader, encodeWsText, writeWsFrame } from "./lib/ws-codec.mjs";
import {
  DEFAULT_GEAR_CONFIG, DEFAULT_STAGE_CONFIG, MAX_STAGE_PRESETS,
  defaultCamConfigForSlot, sanitizeCamConfig, sanitizeCamSlot, sanitizeGearConfig,
  sanitizePresetId, sanitizePresetName, sanitizeStageConfig, sanitizeStagePresetStore,
} from "./lib/suite-configs.mjs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ASSETS_DIR = path.join(__dirname, "assets");
const SHARED_DIR = path.join(__dirname, "shared");
const RAWINPUT_AGENT_BIN = path.join(__dirname, "bin", "rawinput-agent.exe");
const SUITE_OVERLAY_BIN = path.join(__dirname, "bin", "suite-overlay.exe");
const HISTORY_DIR = process.env.HISTORY_DIR ? path.resolve(process.env.HISTORY_DIR) : path.join(__dirname, "data");
const PORT = process.env.PORT !== undefined && process.env.PORT !== "" ? Number(process.env.PORT) : 3030;
const AUTO_SPAWN_INPUT_AGENT = process.env.AUTO_SPAWN_INPUT_AGENT !== "0";
const DISABLE_UDP_DISCOVERY = process.env.DISABLE_UDP_DISCOVERY === "1";
const DEMO_ON_START = process.argv.includes("--demo") || process.env.DEMO === "1";
const RELEASE_APK_PATH = path.resolve(__dirname, "../android/app/build/outputs/apk/release/app-release.apk");
const DEBUG_APK_PATH = path.resolve(__dirname, "../android/app/build/outputs/apk/debug/app-debug.apk");
const VALID_THEMES = new Set(["neon", "ecg", "cyber", "glass", "ring", "pixel"]);

const HTML_ROUTES = {
  "/": "index.html", "/obs": "index.html", "/index.html": "index.html",
  "/cam": "cam.html", "/cam.html": "cam.html",
  "/input": "input.html", "/input.html": "input.html",
  "/gear": "gear.html", "/gear.html": "gear.html",
  "/stage": "stage.html", "/stage.html": "stage.html",
};

let current = {
  bpm: 0, heart_rate: 0, sensor_contact: null, connected: false, stale: true,
  mock: false, ble_state: "IDLE", device: "等待手机反向推流...", address: null,
  rr_ms: [], seq: 1, ts: Date.now(),
};
let currentSnapshotJson = JSON.stringify(current);
let currentSnapshotWsFrame = null;
let currentSnapshotSseFrame = null;

const pendingAsyncSaves = new Map();
function scheduleAsyncSave(key, filePath, getJson) {
  const prev = pendingAsyncSaves.get(key);
  if (prev) clearTimeout(prev.timer);
  const timer = setTimeout(async () => {
    const cur = pendingAsyncSaves.get(key);
    if (!cur || cur.timer !== timer) return;
    pendingAsyncSaves.delete(key);
    const tmp = `${filePath}.tmp`;
    try {
      await fs.promises.mkdir(HISTORY_DIR, { recursive: true });
      await fs.promises.writeFile(tmp, cur.getJson(), "utf8");
      await fs.promises.rename(tmp, filePath);
    } catch (err) {
      try { fs.unlinkSync(tmp); } catch {}
      console.warn(`[ASYNC-CFG:${key}] Save failed: ${err.message}`);
    }
  }, 180);
  timer.unref?.();
  pendingAsyncSaves.set(key, { timer, filePath, getJson });
}

function flushPendingAsyncSavesSync() {
  for (const [k, e] of pendingAsyncSaves.entries()) {
    clearTimeout(e.timer);
    try { fs.mkdirSync(HISTORY_DIR, { recursive: true }); fs.writeFileSync(e.filePath, e.getJson(), "utf8"); }
    catch (err) { console.warn(`[ASYNC-CFG:${k}] Flush failed: ${err.message}`); }
  }
  pendingAsyncSaves.clear();
}

function createJsonConfigStore(key, filePath, initialValue, sanitizeFn) {
  let value = initialValue;
  const load = () => {
    try {
      if (!fs.existsSync(filePath)) return;
      const raw = JSON.parse(fs.readFileSync(filePath, "utf8"));
      const clean = sanitizeFn(raw, value);
      if (clean) {
        if ("userEdited" in clean) clean.userEdited = raw.userEdited !== false;
        if ("updatedAt" in clean) clean.updatedAt = typeof raw.updatedAt === "number" ? raw.updatedAt : Date.now();
        value = clean;
      }
    } catch (err) { console.warn(`[CFG:${key}] Load failed: ${err.message}`); }
  };
  const saveNow = () => {
    const prev = pendingAsyncSaves.get(key);
    if (prev) { clearTimeout(prev.timer); pendingAsyncSaves.delete(key); }
    try { fs.mkdirSync(HISTORY_DIR, { recursive: true }); fs.writeFileSync(filePath, JSON.stringify(value, null, 2), "utf8"); }
    catch (err) { console.warn(`[CFG:${key}] Save failed: ${err.message}`); }
  };
  const schedule = () => scheduleAsyncSave(key, filePath, () => JSON.stringify(value, null, 2));
  load();
  return {
    get: () => value,
    update(raw, { asyncSave = false } = {}) {
      const next = sanitizeFn(raw, value);
      if (!next) return null;
      value = next;
      asyncSave ? schedule() : saveNow();
      return value;
    },
    saveNow,
  };
}

function sanitizeStyle(input, cur) {
  if (!input || typeof input !== "object") return null;
  const s = input.type === "style" && input.style ? input.style : input;
  const midBpm = Number.isFinite(Number(s.midBpm)) ? Math.max(70, Math.min(135, Math.round(Number(s.midBpm)))) : cur.midBpm;
  const rawHigh = Number.isFinite(Number(s.highBpm)) ? Math.max(80, Math.min(180, Math.round(Number(s.highBpm)))) : cur.highBpm;
  return {
    theme: VALID_THEMES.has(s.theme) ? s.theme : cur.theme,
    scale: Number.isFinite(Number(s.scale)) ? Math.max(50, Math.min(250, Math.round(Number(s.scale)))) : cur.scale,
    fontSize: Number.isFinite(Number(s.fontSize)) ? Math.max(36, Math.min(220, Math.round(Number(s.fontSize)))) : cur.fontSize,
    bgAlpha: Number.isFinite(Number(s.bgAlpha)) ? Math.max(-1, Math.min(95, Math.round(Number(s.bgAlpha)))) : cur.bgAlpha,
    fit: typeof s.fit === "boolean" ? s.fit : (cur.fit !== false),
    zoneColor: typeof s.zoneColor === "boolean" ? s.zoneColor : cur.zoneColor,
    customColor: typeof s.customColor === "string" && /^#[0-9a-fA-F]{6}$/.test(s.customColor) ? s.customColor : cur.customColor,
    midBpm,
    highBpm: Math.max(midBpm + 5, rawHigh),
    showHeart: typeof s.showHeart === "boolean" ? s.showHeart : cur.showHeart,
    showEcg: typeof s.showEcg === "boolean" ? s.showEcg : cur.showEcg,
    showUnit: typeof s.showUnit === "boolean" ? s.showUnit : cur.showUnit,
    showMeta: typeof s.showMeta === "boolean" ? s.showMeta : cur.showMeta,
    editorId: typeof s.editorId === "string" ? s.editorId.slice(0, 32) : "",
  };
}

const DEFAULT_STYLE = { theme: "neon", scale: 100, fontSize: 68, bgAlpha: -1, fit: true, zoneColor: true, customColor: "#ff3b6b", midBpm: 92, highBpm: 105, showHeart: true, showEcg: true, showUnit: true, showMeta: true, editorId: "" };
const styleStores = new Map();
function getStyleStore(profileRaw = "obs") {
  const prof = sanitizeProfile(profileRaw);
  if (!styleStores.has(prof)) {
    const seed = prof === "companion" ? { ...getStyleStore("obs").get() } : { ...DEFAULT_STYLE };
    const file = prof === "companion" ? "style-config-companion.json" : "style-config.json";
    styleStores.set(prof, createJsonConfigStore(`style:${prof}`, path.join(HISTORY_DIR, file), seed, sanitizeStyle));
  }
  return styleStores.get(prof);
}
getStyleStore("obs"); getStyleStore("companion");

const camStores = new Map();
function getCamStore(slot = "main", profileRaw = "obs") {
  const s = sanitizeCamSlot(slot);
  const prof = sanitizeProfile(profileRaw);
  const key = `${s}:${prof}`;
  if (!camStores.has(key)) {
    const seed = prof === "companion" ? { ...getCamStore(s, "obs").get() } : defaultCamConfigForSlot(s);
    const base = s === "main" ? "cam-config" : `cam-config-${s}`;
    const file = prof === "companion" ? `${base}-companion.json` : `${base}.json`;
    camStores.set(key, createJsonConfigStore(`cam:${key}`, path.join(HISTORY_DIR, file), seed, sanitizeCamConfig));
  }
  return camStores.get(key);
}
getCamStore("main", "obs"); getCamStore("hand", "obs");
getCamStore("main", "companion"); getCamStore("hand", "companion");

const cloneGearDefaults = (src) => ({
  ...src,
  games: (src.games || []).map((g) => ({ ...g })),
  peripherals: { ...(src.peripherals || {}) },
  stats: { ...(src.stats || {}) },
  pages: [...(src.pages || [])],
});
const gearStores = new Map();
function getGearStore(profileRaw = "obs") {
  const prof = sanitizeProfile(profileRaw);
  if (!gearStores.has(prof)) {
    const seed = prof === "companion" ? cloneGearDefaults(getGearStore("obs").get()) : cloneGearDefaults(DEFAULT_GEAR_CONFIG);
    const file = prof === "companion" ? "gear-config-companion.json" : "gear-config.json";
    gearStores.set(prof, createJsonConfigStore(`gear:${prof}`, path.join(HISTORY_DIR, file), seed, sanitizeGearConfig));
  }
  return gearStores.get(prof);
}
getGearStore("obs"); getGearStore("companion");

const stageStore = createJsonConfigStore(
  "stage", path.join(HISTORY_DIR, "stage-config.json"),
  { ...DEFAULT_STAGE_CONFIG, widgets: Object.fromEntries(Object.entries(DEFAULT_STAGE_CONFIG.widgets).map(([k, v]) => [k, { ...v }])) },
  sanitizeStageConfig
);

const historyStore = createHistoryStore({
  historyDir: HISTORY_DIR,
  historyFile: path.join(HISTORY_DIR, "pulse-history.csv"),
  maxPoints: 30000,
  getStyle: () => getStyleStore("obs").get(),
});
historyStore.load();
const historyFlushTimer = setInterval(() => void historyStore.flushAsync(), 3000);
historyFlushTimer.unref?.();

const wsViewers = new Set();
const wsPhoneRelays = new Set();
const sseClients = new Set();
const waitResolvers = new Set();

function broadcastRole(roles, obj, excludeSocket = null, profileRaw = null) {
  const targetProf = profileRaw === null || profileRaw === undefined ? null : sanitizeProfile(profileRaw);
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    const role = sock._wsRole || "all";
    if (roles && roles.size > 0 && !roles.has(role) && role !== "stage" && role !== "overlay" && role !== "all") continue;
    if (targetProf && (sock._wsProfile || "obs") !== targetProf) continue;
    if (!frame) frame = encodeWsText(JSON.stringify(obj));
    writeWsFrame(wsViewers, sock, frame);
  }
}

function broadcastStyle(profileRaw = "obs", excludeSocket = null) {
  const profile = sanitizeProfile(profileRaw);
  const frame = encodeWsText(JSON.stringify({ type: "style", profile, style: getStyleStore(profile).get() }));
  for (const s of wsViewers) {
    if (s !== excludeSocket && (s._wsProfile || "obs") === profile) writeWsFrame(wsViewers, s, frame);
  }
  if (profile === "obs") {
    for (const s of wsPhoneRelays) if (s !== excludeSocket) writeWsFrame(wsPhoneRelays, s, frame);
  }
}

function broadcastSnapshot() {
  currentSnapshotJson = JSON.stringify(current);
  currentSnapshotWsFrame = null;
  currentSnapshotSseFrame = null;
  if (wsViewers.size > 0) {
    currentSnapshotWsFrame = encodeWsText(currentSnapshotJson);
    for (const sock of wsViewers) writeWsFrame(wsViewers, sock, currentSnapshotWsFrame);
  }
  if (sseClients.size > 0) {
    currentSnapshotSseFrame = `data: ${currentSnapshotJson}\n\n`;
    for (const res of sseClients) {
      if (!res.destroyed && !res.writableEnded) res.write(currentSnapshotSseFrame);
      else sseClients.delete(res);
    }
  }
  for (const resolve of [...waitResolvers]) resolve(current);
}

function broadcastViewerJson(obj, excludeSocket = null) {
  const t = obj && typeof obj.type === "string" ? obj.type : "";
  const isInput = t.startsWith("input_");
  const isInputCfg = t === "input_config";
  const cfgProf = isInputCfg ? sanitizeProfile(obj.profile) : null;
  let frame = null;
  for (const sock of wsViewers) {
    if (sock === excludeSocket) continue;
    if (cfgProf && (sock._wsProfile || "obs") !== cfgProf) continue;
    const role = sock._wsRole || "all";
    if (role === "pulse") continue;
    const match = isInput
      ? (role === "cam" ? !!sock._wantsCamInputPulse : (role === "gear" ? (t === "input_status" || t === "input_event") : true))
      : (role === "stage" || role === "overlay" || role === "all");
    if (!match) continue;
    if (!frame) frame = encodeWsText(JSON.stringify(obj));
    writeWsFrame(wsViewers, sock, frame);
  }
}

const nativeOverlayMgr = createNativeOverlayManager({
  binaryPath: SUITE_OVERLAY_BIN,
  portProvider: () => server.address()?.port || PORT,
  onStatusChange: () => broadcastRole(null, { type: "native_overlay_status", status: nativeOverlayMgr.getStatus() }),
});
const inputHub = createInputHub({
  historyDir: HISTORY_DIR,
  agentBinaryPath: RAWINPUT_AGENT_BIN,
  broadcastViewerJson,
  autoSpawnAgent: AUTO_SPAWN_INPUT_AGENT,
});
const obsSync = createObsSyncManager({
  historyDir: HISTORY_DIR,
  getServerPort: () => server.address()?.port || PORT,
  getStyle: (p) => getStyleStore(p).get(),
  getCam: (s, p) => getCamStore(s, p).get(),
  getInput: (p) => inputHub.getConfig(p),
  getGear: (p) => getGearStore(p).get(),
  disableAutoConnect: process.env.DISABLE_OBS_SYNC === "1",
});

const PRESETS_FILE = path.join(HISTORY_DIR, "stage-presets.json");
const presetSanitizers = {
  stage: (r) => (r && typeof r === "object" ? sanitizeStageConfig(r, DEFAULT_STAGE_CONFIG) : null),
  cam: (slot, r) => (r && typeof r === "object" ? sanitizeCamConfig(r, defaultCamConfigForSlot(slot)) : null),
  input: (r) => (r && typeof r === "object" ? sanitizeInputConfig(r, DEFAULT_INPUT_CONFIG) : null),
  gear: (r) => (r && typeof r === "object" ? sanitizeGearConfig(r, DEFAULT_GEAR_CONFIG) : null),
  style: (r) => (r && typeof r === "object" ? sanitizeStyle(r, getStyleStore("companion").get()) : null),
};
let stagePresetStore = { version: 1, activePresetId: "", presets: [] };
try {
  if (fs.existsSync(PRESETS_FILE)) {
    stagePresetStore = sanitizeStagePresetStore(JSON.parse(fs.readFileSync(PRESETS_FILE, "utf8")), presetSanitizers);
  }
} catch (err) { console.warn(`[STAGE-PRESETS] Load failed: ${err.message}`); }

function saveStagePresets() {
  const tmp = `${PRESETS_FILE}.tmp`;
  try {
    fs.mkdirSync(HISTORY_DIR, { recursive: true });
    fs.writeFileSync(tmp, JSON.stringify(stagePresetStore, null, 2), "utf8");
    fs.renameSync(tmp, PRESETS_FILE);
  } catch (err) {
    try { fs.unlinkSync(tmp); } catch {}
    console.warn(`[STAGE-PRESETS] Save failed: ${err.message}`);
  }
}

function capturePresetSnapshot(profileRaw = "companion") {
  const prof = sanitizeProfile(profileRaw);
  return JSON.parse(JSON.stringify({
    stage: stageStore.get(),
    camMain: getCamStore("main", prof).get(),
    camHand: getCamStore("hand", prof).get(),
    input: inputHub.getConfig(prof),
    gear: getGearStore(prof).get(),
    style: getStyleStore(prof).get(),
  }));
}

function applyIncomingSnapshot(data) {
  if (!data || typeof data !== "object") return;
  const bpm = typeof data.bpm === "number" ? data.bpm : (typeof data.heart_rate === "number" ? data.heart_rate : 0);
  current = { ...current, ...data, bpm, heart_rate: bpm, seq: current.seq + 1, ts: Date.now() };
  if (!current.mock && !current.stale && bpm > 0) historyStore.append(current.ts, bpm);
  broadcastSnapshot();
}

let mockTimer = null, mockTick = 0;
function setMockEnabled(enabled, fixedBpm = null) {
  if (mockTimer) { clearInterval(mockTimer); mockTimer = null; }
  if (!enabled) {
    if (current.mock) {
      current = { ...current, bpm: 0, heart_rate: 0, connected: false, stale: true, mock: false, device: "等待手机反向推流...", seq: current.seq + 1, ts: Date.now() };
      broadcastSnapshot();
    }
    return;
  }
  const emit = () => {
    const bpm = fixedBpm ?? Math.round(94 + 20 * Math.sin(mockTick * 0.25) + 6 * Math.cos(mockTick * 0.09));
    mockTick++;
    applyIncomingSnapshot({ bpm, sensor_contact: true, connected: true, stale: false, mock: true, ble_state: "CONNECTED", device: "本地演示模式", rr_ms: [Math.round(60000 / Math.max(40, bpm))] });
  };
  emit();
  mockTimer = setInterval(emit, 1000);
}
if (DEMO_ON_START) setMockEnabled(true);

const fileCache = new Map();
function getCachedFile(dir, name) {
  const fullPath = path.join(dir, name);
  try {
    const stat = fs.statSync(fullPath);
    if (!stat.isFile()) return null;
    const prev = fileCache.get(fullPath);
    if (prev && prev.mtimeMs === stat.mtimeMs && prev.size === stat.size) return prev;
    const data = fs.readFileSync(fullPath);
    const etag = `"${stat.size.toString(16)}-${Math.trunc(stat.mtimeMs).toString(16)}"`;
    const entry = { data, utf8: null, etag, mtimeMs: stat.mtimeMs, size: stat.size };
    fileCache.set(fullPath, entry);
    return entry;
  } catch {
    fileCache.delete(fullPath);
    return null;
  }
}

const sendJson = (res, status, obj) => {
  res.writeHead(status, { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" });
  res.end(typeof obj === "string" ? obj : JSON.stringify(obj));
};

const safeJson = (val) => JSON.stringify(val).replace(/</g, "\\u003c");

function serveStaticFile(req, res, dir, name, regex, contentTypes, cacheHdr) {
  if (!regex.test(name)) return false;
  const cached = getCachedFile(dir, name);
  if (!cached) return false;
  const ext = path.extname(name).toLowerCase();
  const ctype = contentTypes[ext] || "application/octet-stream";
  if (req.headers["if-none-match"] === cached.etag) {
    res.writeHead(304, { ETag: cached.etag, "Cache-Control": cacheHdr });
    res.end();
    return true;
  }
  res.writeHead(200, { "Content-Type": ctype, "Content-Length": cached.data.length, ETag: cached.etag, "Cache-Control": cacheHdr });
  res.end(req.method === "HEAD" ? "" : cached.data);
  return true;
}

function readJsonBody(req, maxBytes = 262144) {
  return new Promise((resolve) => {
    const chunks = [];
    let total = 0;
    req.on("data", (c) => { total += c.length; if (total <= maxBytes) chunks.push(c); });
    req.on("end", () => { try { resolve(JSON.parse(Buffer.concat(chunks).toString("utf8") || "{}")); } catch { resolve(null); } });
    req.on("error", () => resolve(null));
  });
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, `http://${req.headers.host || "127.0.0.1"}`);
  res.setHeader("Access-Control-Allow-Origin", "*");
  res.setHeader("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
  res.setHeader("Access-Control-Allow-Headers", "Content-Type");
  if (req.method === "OPTIONS") { res.writeHead(204); res.end(); return; }

  const p = url.pathname;
  if (p === "/favicon.ico" || p === "/favicon.svg") {
    const assetName = p === "/favicon.ico" ? "favicon.ico" : "logo-stage.svg";
    if (serveStaticFile(req, res, ASSETS_DIR, assetName, /^[a-z0-9._-]+$/i, { ".ico": "image/x-icon", ".svg": "image/svg+xml; charset=utf-8" }, "public, max-age=3600")) return;
  }
  if (p.startsWith("/assets/")) {
    if (serveStaticFile(req, res, ASSETS_DIR, p.slice(8), /^[a-z0-9_-]+\.(?:png|svg|ico)$/i, { ".png": "image/png", ".svg": "image/svg+xml; charset=utf-8", ".ico": "image/x-icon" }, "public, max-age=3600")) return;
    res.writeHead(404); res.end("asset not found"); return;
  }
  if (p.startsWith("/shared/")) {
    if (serveStaticFile(req, res, SHARED_DIR, p.slice(8), /^[a-z0-9_-]+\.(?:js|css)$/i, { ".js": "application/javascript; charset=utf-8", ".css": "text/css; charset=utf-8" }, "no-cache")) return;
    res.writeHead(404); res.end("shared asset not found"); return;
  }

  if (HTML_ROUTES[p]) {
    const file = HTML_ROUTES[p];
    const cached = getCachedFile(__dirname, file);
    if (!cached) { res.writeHead(404); res.end(`${file} not found`); return; }
    res.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-cache, no-store, must-revalidate" });
    if (req.method === "HEAD") { res.end(""); return; }
    if (!cached.utf8) cached.utf8 = cached.data.toString("utf8");
    const host = req.headers.host || `127.0.0.1:${PORT}`;
    const pageProf = sanitizeProfile(url.searchParams.get("profile"));
    if (file === "index.html") {
      res.end(cached.utf8.replace("<!--PULSE_CONFIG-->", `<script>window.__PULSE_CONFIG__={host:"${host}",profile:"${pageProf}",wsUrl:"ws://${host}/ws?role=pulse&profile=${pageProf}",sseUrl:"/events",pollUrl:"/heartrate",jsonpUrl:"/heartrate.js",camUrl:"/cam",inputUrl:"/input"};window.__PULSE_STYLE__=${safeJson(getStyleStore(pageProf).get())};</script>`));
    } else if (file === "cam.html") {
      const slot = sanitizeCamSlot(url.searchParams.get("slot"));
      res.end(cached.utf8.replace("<!--CAM_CONFIG-->", `<script>window.__PROFILE__=${safeJson(pageProf)};window.__CAM_SLOT__=${safeJson(slot)};window.__CAM_CONFIG__=${safeJson(getCamStore(slot, pageProf).get())};window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};window.__PULSE_STYLE__=${safeJson(getStyleStore(pageProf).get())};</script>`));
    } else if (file === "gear.html") {
      res.end(cached.utf8.replace("<!--GEAR_CONFIG-->", `<script>window.__PROFILE__=${safeJson(pageProf)};window.__GEAR_CONFIG__=${safeJson(getGearStore(pageProf).get())};window.__INPUT_STATUS__=${safeJson(inputHub.getStatusSnapshot())};window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};window.__PULSE_STYLE__=${safeJson(getStyleStore(pageProf).get())};</script>`));
    } else if (file === "input.html") {
      res.end(cached.utf8.replace("<!--INPUT_CONFIG-->", `<script>window.__PROFILE__=${safeJson(pageProf)};window.__INPUT_CONFIG__=${safeJson(inputHub.getConfig(pageProf))};window.__INPUT_STATUS__=${safeJson(inputHub.getStatusSnapshot())};window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};window.__PULSE_STYLE__=${safeJson(getStyleStore(pageProf).get())};</script>`));
    } else {
      res.end(cached.utf8.replace("<!--STAGE_CONFIG-->", `<script>window.__PROFILE__="companion";window.__STAGE_PRESETS__=${safeJson(stagePresetStore)};window.__STAGE_CONFIG__=${safeJson(stageStore.get())};window.__GEAR_CONFIG__=${safeJson(getGearStore("companion").get())};window.__CAM_SLOTS__=${safeJson({ main: getCamStore("main", "companion").get(), hand: getCamStore("hand", "companion").get() })};window.__INPUT_CONFIG__=${safeJson(inputHub.getConfig("companion"))};window.__NATIVE_OVERLAY_STATUS__=${safeJson(nativeOverlayMgr.getStatus())};window.__PULSE_SNAPSHOT__=${currentSnapshotJson.replace(/</g, "\\u003c")};window.__PULSE_STYLE__=${safeJson(getStyleStore("companion").get())};</script>`));
    }
    return;
  }

  if (p === "/heartrate" || p === "/api/hr") {
    const wait = url.searchParams.get("wait");
    const afterRaw = url.searchParams.get("after");
    const afterSeq = afterRaw !== null ? Number(afterRaw) : NaN;
    if (wait === "1" || wait === "true") {
      if (Number.isFinite(afterSeq) && afterSeq >= 0 && current.seq > afterSeq) { sendJson(res, 200, currentSnapshotJson); return; }
      let settled = false, onUpdate = null;
      const timer = setTimeout(() => { if (!settled) { settled = true; waitResolvers.delete(onUpdate); sendJson(res, 200, currentSnapshotJson); } }, 20000);
      onUpdate = (snap) => { if (!settled && !(Number.isFinite(afterSeq) && afterSeq >= 0 && snap.seq <= afterSeq)) { settled = true; clearTimeout(timer); waitResolvers.delete(onUpdate); sendJson(res, 200, currentSnapshotJson); } };
      waitResolvers.add(onUpdate);
      req.on("close", () => { settled = true; clearTimeout(timer); waitResolvers.delete(onUpdate); });
      return;
    }
    sendJson(res, 200, currentSnapshotJson); return;
  }
  if (p === "/json") { sendJson(res, 200, { bpm: current.bpm, measured_at: new Date(current.ts).toISOString() }); return; }
  if (p === "/heartrate.js") {
    const rawCb = url.searchParams.get("callback") || "";
    const cb = /^[A-Za-z0-9_.]{1,64}$/.test(rawCb) ? rawCb : "__pulseJsonp";
    res.writeHead(200, { "Content-Type": "application/javascript; charset=utf-8" });
    res.end(`window["${cb}"]&&window["${cb}"](${currentSnapshotJson});`); return;
  }
  if (p === "/events") {
    res.writeHead(200, { "Content-Type": "text/event-stream; charset=utf-8", "Cache-Control": "no-cache, no-store", Connection: "keep-alive" });
    if (!currentSnapshotSseFrame) currentSnapshotSseFrame = `data: ${currentSnapshotJson}\n\n`;
    res.write(currentSnapshotSseFrame);
    sseClients.add(res);
    const keepalive = setInterval(() => { if (!res.destroyed && !res.writableEnded) res.write(": keepalive\n\n"); }, 8000);
    req.on("close", () => { clearInterval(keepalive); sseClients.delete(res); });
    return;
  }

  if (p === "/api/push" && req.method === "POST") {
    const body = await readJsonBody(req);
    if (!body) { sendJson(res, 400, { ok: false, error: "Invalid JSON" }); return; }
    const snap = body.type === "snapshot" && body.data ? body.data : body;
    console.log(`[HTTP PUSH] from ${req.socket.remoteAddress} bpm=${snap.bpm}`);
    setMockEnabled(false); applyIncomingSnapshot(snap);
    sendJson(res, 200, { ok: true, seq: current.seq, style: getStyleStore("obs").get() }); return;
  }
  if (p === "/api/style") {
    let prof = sanitizeProfile(url.searchParams.get("profile"));
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      if (body && typeof body.profile === "string") prof = sanitizeProfile(body.profile);
      if (getStyleStore(prof).update(body)) { broadcastStyle(prof); if (prof === "obs") obsSync.scheduleSync("pulse"); }
    }
    sendJson(res, 200, getStyleStore(prof).get()); return;
  }
  if (p === "/api/cam-config") {
    let slot = sanitizeCamSlot(url.searchParams.get("slot"));
    let prof = sanitizeProfile(url.searchParams.get("profile"));
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      if (body && typeof body.slot === "string") slot = sanitizeCamSlot(body.slot);
      if (body && typeof body.profile === "string") prof = sanitizeProfile(body.profile);
      if (getCamStore(slot, prof).update(body)) { broadcastRole(new Set(["cam"]), { type: "cam_config", profile: prof, slot, config: getCamStore(slot, prof).get() }, null, prof); if (prof === "obs") obsSync.scheduleSync(slot === "hand" ? "cam-hand" : "cam-main"); }
    }
    sendJson(res, 200, getCamStore(slot, prof).get()); return;
  }
  if (p === "/api/gear-config") {
    let prof = sanitizeProfile(url.searchParams.get("profile"));
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      if (body && typeof body.profile === "string") prof = sanitizeProfile(body.profile);
      if (getGearStore(prof).update(body)) { broadcastRole(new Set(["gear"]), { type: "gear_config", profile: prof, config: getGearStore(prof).get() }, null, prof); if (prof === "obs") obsSync.scheduleSync("gear"); }
    }
    sendJson(res, 200, getGearStore(prof).get()); return;
  }
  if (p === "/api/stage-config") {
    if (req.method === "POST" && stageStore.update(await readJsonBody(req))) broadcastRole(new Set(), { type: "stage_config", config: stageStore.get() }, null, "companion");
    sendJson(res, 200, stageStore.get()); return;
  }
  if (p === "/api/sync-profile" && req.method === "POST") {
    const body = (await readJsonBody(req)) || {};
    const src = sanitizeProfile(body.from || "obs");
    const dst = sanitizeProfile(body.to || "companion");
    if (src !== dst) {
      for (const slot of ["main", "hand"]) {
        if (getCamStore(slot, dst).update({ ...getCamStore(slot, src).get(), editorId: "" })) {
          broadcastRole(new Set(["cam"]), { type: "cam_config", profile: dst, slot, config: getCamStore(slot, dst).get() }, null, dst);
        }
      }
      inputHub.updateConfig({ ...inputHub.getConfig(src), editorId: "" }, null, dst);
      if (getGearStore(dst).update({ ...getGearStore(src).get(), editorId: "" })) {
        broadcastRole(new Set(["gear"]), { type: "gear_config", profile: dst, config: getGearStore(dst).get() }, null, dst);
      }
      if (getStyleStore(dst).update({ ...getStyleStore(src).get(), editorId: "" })) broadcastStyle(dst);
      if (dst === "obs") obsSync.scheduleSync(null);
    }
    sendJson(res, 200, { ok: true, from: src, to: dst, snapshot: capturePresetSnapshot(dst) }); return;
  }

  if (p === "/api/stage-presets" && req.method === "GET") { sendJson(res, 200, { ok: true, ...stagePresetStore }); return; }
  if ((p === "/api/stage-presets/save" || p === "/api/stage-presets") && req.method === "POST") {
    const body = await readJsonBody(req);
    if (!body || typeof body !== "object") { sendJson(res, 400, { ok: false, error: "Invalid JSON" }); return; }
    const targetId = sanitizePresetId(body.id), now = Date.now();
    const rawSnap = body.snapshot && typeof body.snapshot === "object" ? body.snapshot : capturePresetSnapshot();
    const cleanSnap = sanitizeStagePresetStore({ presets: [{ id: targetId || "tmp", name: "tmp", snapshot: rawSnap }] }, presetSanitizers).presets[0]?.snapshot || capturePresetSnapshot();
    let saved = targetId ? stagePresetStore.presets.find((x) => x.id === targetId) : null;
    if (saved) {
      if (typeof body.name === "string" && body.name.trim()) saved.name = sanitizePresetName(body.name, saved.name);
      saved.snapshot = cleanSnap; saved.updatedAt = now;
    } else {
      if (stagePresetStore.presets.length >= MAX_STAGE_PRESETS) { sendJson(res, 400, { ok: false, error: `预设数量已达上限 (${MAX_STAGE_PRESETS})` }); return; }
      let newId = targetId || `preset-${now.toString(36)}-${crypto.randomBytes(2).toString("hex")}`;
      if (stagePresetStore.presets.some((x) => x.id === newId)) newId = `preset-${now.toString(36)}-${crypto.randomBytes(2).toString("hex")}`;
      saved = { id: newId, name: sanitizePresetName(body.name, `方案 ${stagePresetStore.presets.length + 1}`), createdAt: now, updatedAt: now, snapshot: cleanSnap };
      stagePresetStore.presets.unshift(saved);
    }
    stagePresetStore.activePresetId = saved.id;
    saveStagePresets(); broadcastRole(null, { type: "stage_presets", store: stagePresetStore });
    sendJson(res, 200, { ok: true, preset: saved, ...stagePresetStore }); return;
  }
  if (p === "/api/stage-presets/apply" && req.method === "POST") {
    const id = sanitizePresetId((await readJsonBody(req))?.id);
    const preset = id ? stagePresetStore.presets.find((x) => x.id === id) : null;
    if (!preset) { sendJson(res, 404, { ok: false, error: "预设不存在" }); return; }
    const snap = preset.snapshot || {};
    if (snap.stage && stageStore.update({ ...snap.stage, editorId: "" })) broadcastRole(null, { type: "stage_config", config: stageStore.get() }, null, "companion");
    for (const [slot, key] of [["main", "camMain"], ["hand", "camHand"]]) {
      if (snap[key] && getCamStore(slot, "companion").update({ ...snap[key], editorId: "" })) broadcastRole(new Set(["cam"]), { type: "cam_config", profile: "companion", slot, config: getCamStore(slot, "companion").get() }, null, "companion");
    }
    if (snap.input) inputHub.updateConfig({ ...snap.input, editorId: "" }, null, "companion");
    if (snap.gear && getGearStore("companion").update({ ...snap.gear, editorId: "" })) broadcastRole(new Set(["gear"]), { type: "gear_config", profile: "companion", config: getGearStore("companion").get() }, null, "companion");
    if (snap.style && getStyleStore("companion").update({ ...snap.style, editorId: "" })) broadcastStyle("companion");
    stagePresetStore.activePresetId = preset.id;
    saveStagePresets(); broadcastRole(null, { type: "stage_presets", store: stagePresetStore });
    sendJson(res, 200, { ok: true, preset, applied: capturePresetSnapshot(), ...stagePresetStore }); return;
  }
  if (p === "/api/stage-presets/rename" && req.method === "POST") {
    const body = await readJsonBody(req), id = sanitizePresetId(body?.id);
    const preset = id ? stagePresetStore.presets.find((x) => x.id === id) : null;
    if (!preset) { sendJson(res, 404, { ok: false, error: "预设不存在" }); return; }
    preset.name = sanitizePresetName(body?.name, preset.name); preset.updatedAt = Date.now();
    saveStagePresets(); broadcastRole(null, { type: "stage_presets", store: stagePresetStore });
    sendJson(res, 200, { ok: true, preset, ...stagePresetStore }); return;
  }
  if (p === "/api/stage-presets/delete" && req.method === "POST") {
    const id = sanitizePresetId((await readJsonBody(req))?.id), before = stagePresetStore.presets.length;
    stagePresetStore.presets = stagePresetStore.presets.filter((x) => x.id !== id);
    if (stagePresetStore.presets.length === before) { sendJson(res, 404, { ok: false, error: "预设不存在" }); return; }
    if (stagePresetStore.activePresetId === id) stagePresetStore.activePresetId = "";
    saveStagePresets(); broadcastRole(null, { type: "stage_presets", store: stagePresetStore });
    sendJson(res, 200, { ok: true, ...stagePresetStore }); return;
  }
  if (p === "/api/stage-presets/import" && req.method === "POST") {
    const body = await readJsonBody(req);
    if (!body || typeof body !== "object") { sendJson(res, 400, { ok: false, error: "Invalid JSON" }); return; }
    const clean = sanitizeStagePresetStore(body, presetSanitizers);
    const byId = new Map(stagePresetStore.presets.map((x) => [x.id, x]));
    for (const x of clean.presets) byId.set(x.id, x);
    stagePresetStore.presets = Array.from(byId.values()).slice(0, MAX_STAGE_PRESETS);
    if (clean.activePresetId && stagePresetStore.presets.some((x) => x.id === clean.activePresetId)) stagePresetStore.activePresetId = clean.activePresetId;
    saveStagePresets(); broadcastRole(null, { type: "stage_presets", store: stagePresetStore });
    sendJson(res, 200, { ok: true, ...stagePresetStore }); return;
  }

  if (p === "/api/native-overlay/status") { sendJson(res, 200, nativeOverlayMgr.getStatus()); return; }
  if (p === "/api/native-overlay/start" && req.method === "POST") {
    const b = (await readJsonBody(req)) || {}, st = stageStore.get();
    sendJson(res, 200, nativeOverlayMgr.start({ module: typeof b.module === "string" ? b.module : "composite", slot: typeof b.slot === "string" ? b.slot : "main", width: b.width ?? st.canvasW, height: b.height ?? st.canvasH, edit: typeof b.edit === "boolean" ? b.edit : st.editMode, spout: b.spout === true, headless: b.headless === true, spoutName: typeof b.spoutName === "string" ? b.spoutName : "" })); return;
  }
  if (p === "/api/native-overlay/stop" && req.method === "POST") { sendJson(res, 200, nativeOverlayMgr.stop()); return; }
  if (p === "/api/native-overlay/toggle-edit" && req.method === "POST") {
    const b = (await readJsonBody(req)) || {}, cur = stageStore.get();
    const nextEdit = typeof b.editMode === "boolean" ? b.editMode : !cur.editMode;
    stageStore.update({ ...cur, editMode: nextEdit });
    broadcastRole(null, { type: "stage_config", config: stageStore.get() });
    sendJson(res, 200, { editMode: stageStore.get().editMode, stage: stageStore.get(), overlay: nativeOverlayMgr.getStatus() }); return;
  }
  if (p === "/api/desktop-shortcut" && req.method === "POST") {
    if (process.platform !== "win32") { sendJson(res, 400, { ok: false, error: "仅支持 Windows 创建桌面快捷方式" }); return; }
    const body = (await readJsonBody(req)) || {};
    const scriptPath = path.resolve(__dirname, "../scripts/install-desktop-shortcuts.ps1");
    const args = ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", scriptPath];
    if (process.env.DESKTOP_SHORTCUT_DIR) args.push("-DesktopDir", process.env.DESKTOP_SHORTCUT_DIR);
    if (body.includeConsole === true) args.push("-IncludeConsole");
    execFile("powershell.exe", args, { windowsHide: true, timeout: 10000 }, (err, stdout, stderr) => {
      if (err) sendJson(res, 500, { ok: false, error: (stderr || err.message || "创建桌面快捷方式失败").trim() });
      else sendJson(res, 200, { ok: true, shortcutName: "启动直播伴侣透明屏.lnk", shortcuts: ["启动直播伴侣透明屏.lnk", "直播伴侣控制台.lnk"], output: String(stdout || "").trim() });
    });
    return;
  }
  if (p === "/api/input-config") {
    let prof = sanitizeProfile(url.searchParams.get("profile"));
    if (req.method === "POST") {
      const body = await readJsonBody(req);
      if (body && typeof body.profile === "string") prof = sanitizeProfile(body.profile);
      inputHub.updateConfig(body, null, prof);
      if (prof === "obs") obsSync.scheduleSync("input");
    }
    sendJson(res, 200, inputHub.getConfig(prof)); return;
  }
  if (p === "/api/obs-sync/status") { sendJson(res, 200, obsSync.getStatus()); return; }
  if (p === "/api/obs-sync/config" && req.method === "POST") {
    const body = await readJsonBody(req);
    sendJson(res, 200, await obsSync.updateConfig(body)); return;
  }
  if (p === "/api/obs-sync/sync" && req.method === "POST") {
    const body = (await readJsonBody(req)) || {};
    sendJson(res, 200, await obsSync.syncNow(body)); return;
  }
  if (p === "/api/obs-sync/disconnect" && req.method === "POST") {
    sendJson(res, 200, { ok: true, status: obsSync.disconnect() }); return;
  }
  if (p === "/api/input-status") { sendJson(res, 200, inputHub.getStatusSnapshot()); return; }
  if (p === "/api/input-event") {
    if (req.method !== "POST") { sendJson(res, 405, { ok: false, error: "Method Not Allowed" }); return; }
    const b = await readJsonBody(req);
    const handled = Array.isArray(b?.events) ? b.events.reduce((a, ev) => inputHub.handleAgentPayload(ev, "http") || a, false) : inputHub.handleAgentPayload(b, "http");
    sendJson(res, handled ? 200 : 400, { ok: handled, status: inputHub.getStatusSnapshot() }); return;
  }
  if (p === "/api/history") {
    if (req.method === "DELETE") historyStore.clear();
    const endRaw = url.searchParams.get("end"), endMs = endRaw ? Number(endRaw) : null;
    sendJson(res, 200, historyStore.queryJsonCached(url.searchParams.get("range") || "all", 420, Number.isFinite(endMs) ? endMs : null)); return;
  }
  if (p === "/api/history/clear") {
    if (req.method === "POST" || req.method === "DELETE") historyStore.clear();
    sendJson(res, 200, { ok: true }); return;
  }
  if (p === "/api/mock") {
    const en = url.searchParams.get("enable"), bpm = url.searchParams.get("bpm") ? Number(url.searchParams.get("bpm")) : null;
    if (en === "1" || en === "true") setMockEnabled(true, Number.isFinite(bpm) ? bpm : null);
    else if (en === "0" || en === "false") setMockEnabled(false);
    else if (Number.isFinite(bpm)) setMockEnabled(true, bpm);
    sendJson(res, 200, current); return;
  }
  if (p === "/api/health") {
    const snap = inputHub.getStatusSnapshot();
    sendJson(res, 200, {
      ok: true, port: server.address()?.port || PORT, lanIps: listPhysicalIps(false), viewers: wsViewers.size + sseClients.size, phoneRelays: wsPhoneRelays.size,
      bpm: current.bpm, connected: current.connected, mock: current.mock,
      input: { agentConnected: snap.agentConnected, mode: snap.mode, desktop: snap.desktop, eventCount: snap.eventCount, kps: snap.kps, apm: snap.apm },
      nativeOverlay: nativeOverlayMgr.getStatus(),
      obsSync: obsSync.getStatus(),
    });
    return;
  }
  if (p === "/app-debug.apk" || p === "/download" || p === "/release.apk") {
    const useRel = fs.existsSync(RELEASE_APK_PATH) && p !== "/app-debug.apk";
    const filePath = useRel ? RELEASE_APK_PATH : (fs.existsSync(RELEASE_APK_PATH) ? RELEASE_APK_PATH : DEBUG_APK_PATH);
    if (!fs.existsSync(filePath)) { res.writeHead(404); res.end("APK not built"); return; }
    const stat = fs.statSync(filePath), fname = path.basename(filePath).includes("release") ? "MiBandPulse-v1.3.0-release.apk" : "MiBandPulse-v1.3.0-debug.apk";
    res.writeHead(200, { "Content-Type": "application/vnd.android.package-archive", "Content-Length": stat.size, "Content-Disposition": `attachment; filename="${fname}"`, "Cache-Control": "no-store" });
    fs.createReadStream(filePath).pipe(res); return;
  }
  res.writeHead(404); res.end("Not Found");
});

server.on("upgrade", (req, socket) => {
  const key = req.headers["sec-websocket-key"];
  if (!key) { socket.destroy(); return; }
  const url = new URL(req.url, `http://${req.headers.host || "127.0.0.1"}`);
  const accept = crypto.createHash("sha1").update(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64");
  socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
  socket.setNoDelay(true);
  socket.setKeepAlive(true, 5000);

  if (url.pathname === "/ws-input") { inputHub.attachAgentSocket(socket, createWsReader); return; }
  if (url.pathname === "/ws-relay") {
    socket._relayMissed = 0;
    wsPhoneRelays.add(socket);
    socket.write(encodeWsText(JSON.stringify({ type: "style", profile: "obs", style: getStyleStore("obs").get() })));
    const reader = createWsReader((text) => {
      try {
        const msg = JSON.parse(text);
        if (msg.type === "ping") { try { socket.write(encodeWsText('{"type":"pong"}')); } catch {} }
        else if (msg.type === "hello") { try { socket.write(encodeWsText('{"type":"hello_ack","ok":true}')); } catch {} }
        else if (msg.type === "style" && msg.style && getStyleStore("obs").update(msg.style)) { broadcastStyle("obs", socket); obsSync.scheduleSync("pulse"); }
        else if (msg.type === "snapshot" && msg.data) { setMockEnabled(false); applyIncomingSnapshot(msg.data); }
        else if (typeof msg.bpm === "number" || typeof msg.heart_rate === "number") { setMockEnabled(false); applyIncomingSnapshot(msg); }
      } catch {}
    }, () => wsPhoneRelays.delete(socket));
    socket.on("data", (c) => { socket._relayMissed = 0; reader.push(c, socket); });
    socket.on("close", () => wsPhoneRelays.delete(socket));
    socket.on("error", () => wsPhoneRelays.delete(socket));
    return;
  }

  const role = url.searchParams.get("role") || "all";
  const profileParam = url.searchParams.get("profile");
  const wsProfile = profileParam ? sanitizeProfile(profileParam) : (role === "stage" || role === "overlay" ? "companion" : "obs");
  socket._wsRole = role;
  socket._wsProfile = wsProfile;
  socket._wantsCamInputPulse = url.searchParams.get("inputPulse") === "1";
  wsViewers.add(socket);
  if (!currentSnapshotWsFrame) currentSnapshotWsFrame = encodeWsText(currentSnapshotJson);
  socket.write(currentSnapshotWsFrame);
  socket.write(encodeWsText(JSON.stringify({ type: "style", profile: wsProfile, style: getStyleStore(wsProfile).get() })));
  if (role === "cam") {
    const slot = sanitizeCamSlot(url.searchParams.get("slot"));
    socket.write(encodeWsText(JSON.stringify({ type: "cam_config", profile: wsProfile, slot, config: getCamStore(slot, wsProfile).get() })));
  } else if (role === "stage" || role === "overlay" || role === "all") {
    socket.write(encodeWsText(JSON.stringify({ type: "cam_config", profile: wsProfile, slot: "main", config: getCamStore("main", wsProfile).get() })));
    socket.write(encodeWsText(JSON.stringify({ type: "cam_config", profile: wsProfile, slot: "hand", config: getCamStore("hand", wsProfile).get() })));
  }
  if (role === "input" || role === "stage" || role === "overlay" || role === "all") {
    for (const obj of inputHub.getInitialWsFrames(wsProfile)) socket.write(encodeWsText(JSON.stringify(obj)));
  } else if (role === "gear") {
    socket.write(encodeWsText(JSON.stringify({ type: "input_status", status: inputHub.getStatusSnapshot() })));
  }
  if (role === "gear" || role === "stage" || role === "overlay" || role === "all") socket.write(encodeWsText(JSON.stringify({ type: "gear_config", profile: wsProfile, config: getGearStore(wsProfile).get() })));
  if (role === "stage" || role === "overlay" || role === "all") {
    socket.write(encodeWsText(JSON.stringify({ type: "stage_config", config: stageStore.get() })));
    socket.write(encodeWsText(JSON.stringify({ type: "stage_presets", store: stagePresetStore })));
    socket.write(encodeWsText(JSON.stringify({ type: "native_overlay_status", status: nativeOverlayMgr.getStatus() })));
  }

  const reader = createWsReader((text) => {
    try {
      const m = JSON.parse(text);
      const targetProf = m.profile ? sanitizeProfile(m.profile) : wsProfile;
      if (m.type === "style" && m.style && getStyleStore(targetProf).update(m.style, { asyncSave: true })) { broadcastStyle(targetProf, socket); if (targetProf === "obs") obsSync.scheduleSync("pulse"); }
      else if (m.type === "cam_config" && m.config) {
        const slot = sanitizeCamSlot(m.slot || m.config.slot);
        if (getCamStore(slot, targetProf).update(m.config, { asyncSave: true })) { broadcastRole(new Set(["cam"]), { type: "cam_config", profile: targetProf, slot, config: getCamStore(slot, targetProf).get() }, socket, targetProf); if (targetProf === "obs") obsSync.scheduleSync(slot === "hand" ? "cam-hand" : "cam-main"); }
      } else if (m.type === "input_config" && m.config) { inputHub.updateConfig(m.config, socket, targetProf); if (targetProf === "obs") obsSync.scheduleSync("input"); }
      else if (m.type === "gear_config" && m.config && getGearStore(targetProf).update(m.config, { asyncSave: true })) { broadcastRole(new Set(["gear"]), { type: "gear_config", profile: targetProf, config: getGearStore(targetProf).get() }, socket, targetProf); if (targetProf === "obs") obsSync.scheduleSync("gear"); }
      else if (m.type === "stage_config" && m.config && stageStore.update(m.config, { asyncSave: true })) broadcastRole(null, { type: "stage_config", config: stageStore.get() }, socket, "companion");
      else if (m.type === "input_event" || m.type === "clear_all") inputHub.handleAgentPayload(m, "ws-test");
      else if (m.type === "music_state" || m.type === "danmaku_event" || m.type === "highlight_event") broadcastViewerJson(m, socket);
      else if (m.type === "command") { const f = encodeWsText(JSON.stringify(m)); for (const p of wsPhoneRelays) if (!p.destroyed) p.write(f); }
    } catch {}
  }, () => wsViewers.delete(socket));
  socket.on("data", (c) => reader.push(c, socket));
  socket.on("close", () => wsViewers.delete(socket));
  socket.on("error", () => wsViewers.delete(socket));
});

const IGNORED_IFACE = /(loopback|mihomo|clash|meta|wintun|wireguard|\btun\b|\btap\b|\bwg\d*\b|\butun\d*\b|radmin|zerotier|tailscale|vethernet|hyper-v|wsl|vmware|vbox|virtualbox|bluetooth|hamachi|npcap|openvpn|nekoray|sing-box|v2ray)/i;
const isVirtualIp = (ip) => !ip || ip.startsWith("127.") || ip.startsWith("169.254.") || ip.startsWith("198.18.") || ip.startsWith("198.19.") || ip.startsWith("26.") || /^100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7])\./.test(ip);
function listPhysicalIps(withName = false) {
  const scored = [], nets = os.networkInterfaces();
  for (const name of Object.keys(nets)) {
    if (IGNORED_IFACE.test(name)) continue;
    const low = name.toLowerCase();
    const ifaceBias = (low.includes("以太网") || low.includes("ethernet") || low.includes("wi-fi") || low.includes("wlan")) ? 0 : 1;
    for (const info of nets[name] || []) {
      if (info.family === "IPv4" && !info.internal && !isVirtualIp(info.address)) {
        const netBias = info.address.startsWith("192.168.") ? 0 : (info.address.startsWith("10.") ? 2 : 4);
        scored.push({ score: netBias + ifaceBias, val: withName ? `${name}: ${info.address}` : info.address });
      }
    }
  }
  scored.sort((a, b) => a.score - b.score);
  return [...new Set(scored.map((x) => x.val))];
}

function sortIpsForPeer(ips, peerIp) {
  if (!peerIp || !peerIp.includes(".")) return ips;
  const parts = peerIp.split(".");
  if (parts.length !== 4) return ips;
  const p24 = `${parts[0]}.${parts[1]}.${parts[2]}.`;
  const p16 = `${parts[0]}.${parts[1]}.`;
  return [...ips].sort((a, b) => {
    const sa = a.startsWith(p24) ? 0 : (a.startsWith(p16) ? 1 : 2);
    const sb = b.startsWith(p24) ? 0 : (b.startsWith(p16) ? 1 : 2);
    return sa - sb;
  });
}

const phoneRelayHeartbeat = setInterval(() => {
  if (wsPhoneRelays.size === 0) return;
  const pingFrame = encodeWsFrame(0x9, Buffer.from("hb"));
  for (const sock of [...wsPhoneRelays]) {
    if (sock.destroyed || !sock.writable) { wsPhoneRelays.delete(sock); continue; }
    sock._relayMissed = (sock._relayMissed || 0) + 1;
    if (sock._relayMissed >= 3) {
      wsPhoneRelays.delete(sock);
      try { sock.destroy(); } catch {}
      continue;
    }
    try { sock.write(pingFrame); } catch { wsPhoneRelays.delete(sock); try { sock.destroy(); } catch {} }
  }
}, 10000);
phoneRelayHeartbeat.unref?.();

const DISCOVERY_PORT = Number(process.env.DISCOVERY_PORT || 3031);
let udpServer = null;
function startUdpDiscovery() {
  if (DISABLE_UDP_DISCOVERY || udpServer) return;
  udpServer = dgram.createSocket({ type: "udp4", reuseAddr: true });
  udpServer.on("message", (msg, rinfo) => {
    const trimmed = msg.toString("utf8").trim();
    if (trimmed === "MIBAND_DISCOVER" || trimmed.startsWith("MIBAND_DISCOVER ")) {
      const ips = sortIpsForPeer(listPhysicalIps(false), rinfo.address);
      const payload = Buffer.from(JSON.stringify({ ok: true, engine: "node", port: server.address()?.port || PORT, ips }), "utf8");
      udpServer.send(payload, rinfo.port, rinfo.address, () => {});
    }
  });
  udpServer.on("error", (err) => console.warn(`[UDP DISCOVERY WARN] port=${DISCOVERY_PORT} ${err.message}`));
  udpServer.bind(DISCOVERY_PORT, "0.0.0.0", () => {
    try { udpServer.setBroadcast(true); } catch {}
    console.log(`UDP Auto-Discovery listening on 0.0.0.0:${DISCOVERY_PORT} (for zero-config phone search)`);
  });
}

function shutdownGracefully(code = 0) {
  clearInterval(historyFlushTimer);
  clearInterval(phoneRelayHeartbeat);
  flushPendingAsyncSavesSync();
  historyStore.flushSync();
  inputHub?.stop();
  obsSync?.stop();
  nativeOverlayMgr?.stop();
  process.exit(code);
}
process.on("SIGINT", () => shutdownGracefully(0));
process.on("SIGTERM", () => shutdownGracefully(0));
process.on("SIGBREAK", () => shutdownGracefully(0));

server.on("error", (err) => {
  if (err && err.code === "EADDRINUSE") {
    console.warn(`[SERVER] Port ${PORT} is already in use; assuming OBS Streamer Suite is already running.`);
    shutdownGracefully(0);
  }
  console.error(`[SERVER ERROR] ${err?.message || err}`);
  shutdownGracefully(1);
});

server.listen(PORT, "0.0.0.0", () => {
  startUdpDiscovery();
  inputHub.startChildAgentIfEnabled();
  const st = stageStore.get();
  if (st.autoLaunchNative && process.env.DISABLE_NATIVE_OVERLAY !== "1") {
    nativeOverlayMgr.start({ module: "composite", slot: "main", width: st.canvasW, height: st.canvasH, edit: false });
  }
  const actualPort = server.address()?.port || PORT;
  console.log(`OBS Streamer Suite Server running on port ${actualPort}`);
  console.log(`Local LAN IPs (enter in Phone App): ${listPhysicalIps(true).join(" | ") || "127.0.0.1"}`);
});
