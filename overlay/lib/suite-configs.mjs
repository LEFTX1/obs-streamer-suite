const HEX6_RE = /^#[0-9a-fA-F]{6}$/;
const SLOT_RE = /^[a-z0-9_-]{1,20}$/;

function clampNum(v, min, max, fallback) {
  const n = Number(v);
  if (!Number.isFinite(n)) return fallback;
  return Math.max(min, Math.min(max, n));
}

function cleanStr(v, maxLen, fallback = "") {
  if (typeof v !== "string") return fallback;
  return v.slice(0, maxLen);
}

export function sanitizeCamSlot(raw) {
  const s = String(raw || "main").trim().toLowerCase();
  if (!s || !SLOT_RE.test(s)) return "main";
  return s;
}

export const DEFAULT_CAM_CONFIG_MAIN = {
  preset: "yt-red",
  w: 640,
  h: 360,
  corner: "chamfer",
  thick: 6,
  cornerSize: 18,
  glow: 70,
  c1: "#ff0033",
  c2: "#ff4d6d",
  showLive: true,
  showBar: true,
  showBrackets: true,
  bpmSync: false,
  lockRatio: false,
  obsFit: "ratio",
  tag: "GAMING LIVE",
  badgePos: "tl",
  inputPulse: false,
  editorId: "",
  userEdited: false,
  updatedAt: 0,
};

export const DEFAULT_CAM_CONFIG_HAND = {
  preset: "val-clove",
  w: 380,
  h: 285,
  corner: "chamfer",
  thick: 4.5,
  cornerSize: 14,
  glow: 60,
  c1: "#38bdf8",
  c2: "#e879f9",
  showLive: true,
  showBar: false,
  showBrackets: true,
  bpmSync: false,
  lockRatio: false,
  obsFit: "ratio",
  tag: "HANDCAM",
  badgePos: "tl",
  inputPulse: true,
  editorId: "",
  userEdited: false,
  updatedAt: 0,
};

export function defaultCamConfigForSlot(slot) {
  return sanitizeCamSlot(slot) === "hand"
    ? { ...DEFAULT_CAM_CONFIG_HAND }
    : { ...DEFAULT_CAM_CONFIG_MAIN };
}

export function sanitizeCamConfig(raw, current = DEFAULT_CAM_CONFIG_MAIN) {
  if (!raw || typeof raw !== "object") return null;
  const src = raw.type === "cam_config" && raw.config ? raw.config : raw;
  const presets = new Set(["yt-red", "yt-gold", "val-clove", "minimal"]);
  const corners = new Set(["chamfer", "round", "sharp"]);
  const badgePositions = new Set(["tl", "tr", "bl", "br"]);
  return {
    preset: presets.has(src.preset) ? src.preset : current.preset,
    w: Math.round(clampNum(src.w, 120, 1920, current.w)),
    h: Math.round(clampNum(src.h, 90, 1080, current.h)),
    corner: corners.has(src.corner) ? src.corner : current.corner,
    thick: Math.round(clampNum(src.thick, 2, 36, current.thick) * 2) / 2,
    cornerSize: Math.round(clampNum(src.cornerSize, 4, 60, current.cornerSize)),
    glow: Math.round(clampNum(src.glow, 0, 100, current.glow)),
    c1: typeof src.c1 === "string" && HEX6_RE.test(src.c1) ? src.c1 : current.c1,
    c2: typeof src.c2 === "string" && HEX6_RE.test(src.c2) ? src.c2 : current.c2,
    showLive: typeof src.showLive === "boolean" ? src.showLive : current.showLive,
    showBar: typeof src.showBar === "boolean" ? src.showBar : current.showBar,
    showBrackets: typeof src.showBrackets === "boolean" ? src.showBrackets : current.showBrackets,
    bpmSync: typeof src.bpmSync === "boolean" ? src.bpmSync : current.bpmSync,
    lockRatio: typeof src.lockRatio === "boolean" ? src.lockRatio : current.lockRatio,
    obsFit: src.obsFit === "fill" ? "fill" : (src.obsFit === "ratio" ? "ratio" : current.obsFit),
    tag: typeof src.tag === "string" ? src.tag.slice(0, 24) : current.tag,
    badgePos: badgePositions.has(src.badgePos) ? src.badgePos : (current.badgePos || "tl"),
    inputPulse: typeof src.inputPulse === "boolean" ? src.inputPulse : !!current.inputPulse,
    editorId: cleanStr(src.editorId, 32, ""),
    userEdited: true,
    updatedAt: Date.now(),
  };
}

export const DEFAULT_GEAR_CONFIG = {
  displayMode: "ticker",
  activeGameId: "valorant",
  games: [
    {
      id: "valorant",
      name: "VALORANT",
      dpi: 800,
      sens: 0.3,
      yaw: 0.07,
      scopeNote: "800 × 0.30",
      crosshair: "",
    },
    {
      id: "ow2",
      name: "OVERWATCH 2",
      dpi: 800,
      sens: 4.5,
      yaw: 0.0066,
      scopeNote: "全英雄通用",
      crosshair: "",
    },
    {
      id: "cs2",
      name: "CS2",
      dpi: 800,
      sens: 0.95,
      yaw: 0.022,
      scopeNote: "",
      crosshair: "",
    },
  ],
  peripherals: {
    mouse: "毒蝰 Mini 有线",
    keyboard: "醉鹿 G60",
    mousepad: "国产剑匠零 20r",
    headset: "",
    monitor: "",
    extra: "",
  },
  stats: {
    showStats: false,
    wins: 0,
    losses: 0,
    showPeakHr: true,
    showPeakKps: true,
  },
  pages: ["sens", "gear"],
  intervalSec: 5,
  theme: "cyber-outline",
  accent: "#38bdf8",
  bpmSync: true,
  opacity: 92,
  solidBg: false,
  width: 360,
  scale: 100,
  obsFit: false,
  editorId: "",
  userEdited: false,
  updatedAt: 0,
};

export function sanitizeGearConfig(raw, current = DEFAULT_GEAR_CONFIG) {
  if (!raw || typeof raw !== "object") return null;
  const src = raw.type === "gear_config" && raw.config ? raw.config : raw;
  const validPages = new Set(["sens", "gear", "stats"]);
  const validDisplayModes = new Set(["ticker", "bare", "card"]);
  const validThemes = new Set(["cyber-outline", "neon-purple", "yt-red", "val-cyan", "glass-dark"]);

  let games = (current.games || DEFAULT_GEAR_CONFIG.games).map((g) => ({ ...g }));
  if (Array.isArray(src.games) && src.games.length > 0) {
    const cleaned = [];
    for (let i = 0; i < Math.min(12, src.games.length); i++) {
      const g = src.games[i];
      if (!g || typeof g !== "object") continue;
      const rawId = cleanStr(g.id, 24, `game-${i + 1}`).toLowerCase().replace(/[^a-z0-9_-]/g, "");
      const id = rawId || `game-${i + 1}`;
      cleaned.push({
        id,
        name: cleanStr(g.name, 28, "GAME").trim() || "GAME",
        dpi: Math.round(clampNum(g.dpi, 100, 32000, 800)),
        sens: Math.round(clampNum(g.sens, 0.01, 200, 1.0) * 1000) / 1000,
        yaw: Math.round(clampNum(g.yaw, 0.001, 1.0, 0.022) * 100000) / 100000,
        scopeNote: cleanStr(g.scopeNote, 48, ""),
        crosshair: cleanStr(g.crosshair, 64, ""),
      });
    }
    if (cleaned.length > 0) games = cleaned;
  }

  let activeGameId = cleanStr(src.activeGameId, 24, current.activeGameId || games[0].id);
  if (!games.some((g) => g.id === activeGameId)) {
    activeGameId = games[0].id;
  }

  const curP = current.peripherals || DEFAULT_GEAR_CONFIG.peripherals;
  const srcP = src.peripherals && typeof src.peripherals === "object" ? src.peripherals : {};
  const peripherals = {
    mouse: cleanStr(srcP.mouse, 48, curP.mouse),
    keyboard: cleanStr(srcP.keyboard, 48, curP.keyboard),
    mousepad: cleanStr(srcP.mousepad, 48, curP.mousepad),
    headset: cleanStr(srcP.headset, 48, curP.headset),
    monitor: cleanStr(srcP.monitor, 48, curP.monitor),
    extra: cleanStr(srcP.extra, 64, curP.extra),
  };

  const curS = current.stats || DEFAULT_GEAR_CONFIG.stats;
  const srcS = src.stats && typeof src.stats === "object" ? src.stats : {};
  const stats = {
    showStats: typeof srcS.showStats === "boolean" ? srcS.showStats : !!curS.showStats,
    wins: Math.round(clampNum(srcS.wins, 0, 999, curS.wins ?? 0)),
    losses: Math.round(clampNum(srcS.losses, 0, 999, curS.losses ?? 0)),
    showPeakHr: typeof srcS.showPeakHr === "boolean" ? srcS.showPeakHr : !!curS.showPeakHr,
    showPeakKps: typeof srcS.showPeakKps === "boolean" ? srcS.showPeakKps : !!curS.showPeakKps,
  };

  let pages = Array.isArray(current.pages) ? [...current.pages] : ["sens", "gear"];
  if (Array.isArray(src.pages)) {
    const filtered = [];
    for (const p of src.pages) {
      if (typeof p === "string" && validPages.has(p) && !filtered.includes(p)) {
        filtered.push(p);
      }
    }
    if (filtered.length > 0) pages = filtered;
  }

  return {
    displayMode: validDisplayModes.has(src.displayMode) ? src.displayMode : (current.displayMode || "ticker"),
    activeGameId,
    games,
    peripherals,
    stats,
    pages,
    intervalSec: Math.round(clampNum(src.intervalSec, 2, 60, current.intervalSec ?? 5)),
    theme: validThemes.has(src.theme) ? src.theme : (current.theme || "cyber-outline"),
    accent: typeof src.accent === "string" && HEX6_RE.test(src.accent) ? src.accent : (current.accent || "#38bdf8"),
    bpmSync: typeof src.bpmSync === "boolean" ? src.bpmSync : !!current.bpmSync,
    opacity: Math.round(clampNum(src.opacity, 20, 100, current.opacity ?? 92)),
    solidBg: typeof src.solidBg === "boolean" ? src.solidBg : !!current.solidBg,
    width: Math.round(clampNum(src.width, 220, 560, current.width ?? 360)),
    scale: Math.round(clampNum(src.scale, 25, 200, current.scale ?? 100)),
    obsFit: typeof src.obsFit === "boolean" ? src.obsFit : !!current.obsFit,
    editorId: cleanStr(src.editorId, 32, ""),
    userEdited: true,
    updatedAt: Date.now(),
  };
}

export const STAGE_WIDGET_IDS = ["pulse", "input-kbd", "input-mouse", "cam-main", "cam-hand", "gear"];

export const DEFAULT_STAGE_CONFIG = {
  canvasW: 1920,
  canvasH: 1080,
  editMode: false,
  showSafeZones: false,
  autoLaunchNative: false,
  widgets: {
    pulse: { enabled: true, x: 40, y: 820, scale: 1, scaleX: 1, scaleY: 1, zIndex: 20, locked: false },
    "input-kbd": { enabled: true, x: 560, y: 830, scale: 1, scaleX: 1, scaleY: 1, zIndex: 30, locked: false },
    "input-mouse": { enabled: true, x: 830, y: 830, scale: 1, scaleX: 1, scaleY: 1, zIndex: 31, locked: false },
    "cam-main": { enabled: false, x: 0, y: 40, scale: 1, scaleX: 1, scaleY: 1, zIndex: 10, locked: false },
    "cam-hand": { enabled: true, x: 1480, y: 670, scale: 1, scaleX: 1, scaleY: 1, zIndex: 15, locked: false },
    gear: { enabled: true, x: 1520, y: 40, scale: 1, scaleX: 1, scaleY: 1, zIndex: 25, locked: false },
  },
  editorId: "",
  userEdited: false,
  updatedAt: 0,
};

export function sanitizeStageConfig(raw, current = DEFAULT_STAGE_CONFIG) {
  if (!raw || typeof raw !== "object") return null;
  const src = raw.type === "stage_config" && raw.config ? raw.config : raw;
  const canvasW = Math.round(clampNum(src.canvasW, 640, 3840, current.canvasW ?? 1920));
  const canvasH = Math.round(clampNum(src.canvasH, 360, 2160, current.canvasH ?? 1080));
  const minX = -120;
  const minY = -120;
  const maxX = Math.max(0, canvasW - 24);
  const maxY = Math.max(0, canvasH - 24);

  const widgets = {};
  const srcW = src.widgets && typeof src.widgets === "object" ? src.widgets : {};
  const legacyInput = srcW.input && typeof srcW.input === "object" ? srcW.input : null;

  for (const id of STAGE_WIDGET_IDS) {
    const curSlot = current.widgets?.[id] || DEFAULT_STAGE_CONFIG.widgets[id];
    let inSlot = srcW[id] && typeof srcW[id] === "object" ? srcW[id] : null;
    let dx = 0;
    let dz = 0;
    if (!inSlot && legacyInput) {
      if (id === "input-kbd") {
        inSlot = legacyInput;
      } else if (id === "input-mouse") {
        inSlot = legacyInput;
        dx = 280;
        dz = 1;
      }
    }
    inSlot = inSlot || {};

    const curScale = clampNum(curSlot.scale, 0.25, 3, 1);
    const curScaleX = clampNum(curSlot.scaleX ?? curScale, 0.25, 3, curScale);
    const curScaleY = clampNum(curSlot.scaleY ?? curScale, 0.25, 3, curScale);
    let scaleX = curScaleX;
    let scaleY = curScaleY;
    let scale = curScale;
    if (inSlot.scaleX !== undefined || inSlot.scaleY !== undefined) {
      const baseIn = inSlot.scale !== undefined ? clampNum(inSlot.scale, 0.25, 3, curScale) : null;
      scaleX = Math.round(clampNum(inSlot.scaleX ?? baseIn ?? curScaleX, 0.25, 3, curScaleX) * 100) / 100;
      scaleY = Math.round(clampNum(inSlot.scaleY ?? baseIn ?? curScaleY, 0.25, 3, curScaleY) * 100) / 100;
      scale = Math.round(((scaleX + scaleY) / 2) * 100) / 100;
    } else if (inSlot.scale !== undefined) {
      scale = Math.round(clampNum(inSlot.scale, 0.25, 3, curScale) * 100) / 100;
      scaleX = scale;
      scaleY = scale;
    }

    const rawX = inSlot.x !== undefined ? Number(inSlot.x) + dx : curSlot.x;
    const rawY = inSlot.y !== undefined ? Number(inSlot.y) : curSlot.y;
    widgets[id] = {
      enabled: typeof inSlot.enabled === "boolean" ? inSlot.enabled : !!curSlot.enabled,
      x: Math.round(clampNum(rawX, minX, maxX, curSlot.x)),
      y: Math.round(clampNum(rawY, minY, maxY, curSlot.y)),
      scale,
      scaleX,
      scaleY,
      zIndex: Math.round(clampNum(inSlot.zIndex !== undefined ? Number(inSlot.zIndex) + dz : curSlot.zIndex, 0, 100, curSlot.zIndex)),
      locked: typeof inSlot.locked === "boolean" ? inSlot.locked : !!curSlot.locked,
    };
  }

  return {
    canvasW,
    canvasH,
    editMode: typeof src.editMode === "boolean" ? src.editMode : !!current.editMode,
    showSafeZones: typeof src.showSafeZones === "boolean" ? src.showSafeZones : !!current.showSafeZones,
    autoLaunchNative: typeof src.autoLaunchNative === "boolean" ? src.autoLaunchNative : !!current.autoLaunchNative,
    widgets,
    editorId: cleanStr(src.editorId, 32, ""),
    userEdited: true,
    updatedAt: Date.now(),
  };
}

export const MAX_STAGE_PRESETS = 40;
const PRESET_ID_RE = /^[a-z0-9_-]{1,40}$/;

export function sanitizePresetId(raw) {
  const s = String(raw || "").trim().toLowerCase();
  if (!s || !PRESET_ID_RE.test(s)) return "";
  return s;
}

export function sanitizePresetName(raw, fallback = "未命名方案") {
  if (typeof raw !== "string") return fallback;
  const cleaned = raw.replace(/[\x00-\x1f\x7f]+/g, " ").trim().slice(0, 32).trim();
  return cleaned || fallback;
}

export function sanitizeStagePresetStore(raw, sanitizers = {}) {
  const src = raw && typeof raw === "object" ? raw : {};
  const listIn = Array.isArray(src.presets) ? src.presets : [];
  const seen = new Set();
  const presets = [];
  const now = Date.now();

  for (let i = 0; i < listIn.length && presets.length < MAX_STAGE_PRESETS; i++) {
    const item = listIn[i];
    if (!item || typeof item !== "object") continue;
    const id = sanitizePresetId(item.id);
    if (!id || seen.has(id)) continue;
    seen.add(id);

    const rawSnap = item.snapshot && typeof item.snapshot === "object" ? item.snapshot : {};
    const snapshot = {
      stage: sanitizers.stage ? sanitizers.stage(rawSnap.stage) : null,
      camMain: sanitizers.cam ? sanitizers.cam("main", rawSnap.camMain) : null,
      camHand: sanitizers.cam ? sanitizers.cam("hand", rawSnap.camHand) : null,
      input: sanitizers.input ? sanitizers.input(rawSnap.input) : null,
      gear: sanitizers.gear ? sanitizers.gear(rawSnap.gear) : null,
      style: sanitizers.style ? sanitizers.style(rawSnap.style) : null,
    };

    presets.push({
      id,
      name: sanitizePresetName(item.name, "未命名方案"),
      createdAt: Number.isFinite(Number(item.createdAt)) && Number(item.createdAt) > 0 ? Number(item.createdAt) : now,
      updatedAt: Number.isFinite(Number(item.updatedAt)) && Number(item.updatedAt) > 0 ? Number(item.updatedAt) : now,
      snapshot,
    });
  }

  let activePresetId = sanitizePresetId(src.activePresetId);
  if (activePresetId && !seen.has(activePresetId)) {
    activePresetId = "";
  }

  return {
    version: 1,
    activePresetId,
    presets,
  };
}
