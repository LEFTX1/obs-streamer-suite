import net from "node:net";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const DESIGN_SPEC_PATH = path.resolve(__dirname, "../../shared/design-spec.json");
const DESIGN_SPEC = JSON.parse(fs.readFileSync(DESIGN_SPEC_PATH, "utf8"));

const EMPTY_BUF = Buffer.alloc(0);

function clamp(v, min, max, fallback = min) {
  const n = Number(v);
  if (!Number.isFinite(n)) return fallback;
  return Math.max(min, Math.min(max, n));
}

function sanitizeHost(raw) {
  const s = String(raw || "").trim().replace(/^wss?:\/\//i, "").replace(/\/.*$/, "");
  if (!s || !/^[a-zA-Z0-9._:\-[\]]{1,64}$/.test(s)) return "127.0.0.1";
  return s;
}

function isLocalOrLanHost(hostRaw) {
  const h = String(hostRaw || "").toLowerCase().replace(/^\[|\]$/g, "");
  if (h === "127.0.0.1" || h === "localhost" || h === "::1") return true;
  if (/^10\.\d{1,3}\.\d{1,3}\.\d{1,3}$/.test(h)) return true;
  if (/^192\.168\.\d{1,3}\.\d{1,3}$/.test(h)) return true;
  const m172 = /^172\.(\d{1,3})\.\d{1,3}\.\d{1,3}$/.exec(h);
  if (m172 && Number(m172[1]) >= 16 && Number(m172[1]) <= 31) return true;
  return false;
}

export function classifyObsBrowserUrl(rawUrl, serverPort) {
  if (typeof rawUrl !== "string" || !rawUrl.trim()) return null;
  let parsed;
  try {
    parsed = new URL(rawUrl.trim());
  } catch {
    return null;
  }
  if (parsed.protocol !== "http:" && parsed.protocol !== "https:") return null;
  if (!isLocalOrLanHost(parsed.hostname)) return null;
  const expectedPort = Number(serverPort);
  const urlPort = parsed.port ? Number(parsed.port) : (parsed.protocol === "https:" ? 443 : 80);
  if (Number.isFinite(expectedPort) && expectedPort > 0 && urlPort !== expectedPort) return null;

  const p = parsed.pathname.toLowerCase();
  if (p === "/" || p === "/obs" || p === "/index.html") {
    return { widget: "pulse", part: "all" };
  }
  if (p === "/input" || p === "/input.html") {
    const rawPart = (parsed.searchParams.get("part") || "").toLowerCase();
    const part = rawPart === "kbd" ? "kbd" : (rawPart === "mouse" ? "mouse" : "all");
    return { widget: "input", part };
  }
  if (p === "/cam" || p === "/cam.html") {
    const slot = (parsed.searchParams.get("slot") || "").toLowerCase() === "hand" ? "cam-hand" : "cam-main";
    return { widget: slot, part: "all" };
  }
  if (p === "/gear" || p === "/gear.html") {
    return { widget: "gear", part: "all" };
  }
  return null;
}

export function computeWidgetObsSize(widget, stores, part = "all") {
  if (widget === "input") {
    const cfg = (stores.getInput ? stores.getInput("obs") : null) || {};
    const inp = DESIGN_SPEC.input;
    const KU = inp.keyUnit;
    const KH = inp.keyHeight;
    const KG = inp.keyGap;
    const rows = inp.layouts[cfg.layout] || inp.layouts["wasd-minimal"];
    const rad = (clamp(cfg.slant, 0, 18, 10) * Math.PI) / 180;
    const halfSkew = +(0.5 * KH * Math.tan(rad)).toFixed(2);
    const skewBleed = Math.ceil(halfSkew) + 2;
    const partMode = part === "kbd" ? "kbd" : (part === "mouse" ? "mouse" : "all");
    const kbdW = Math.max(
      ...rows.map((row) =>
        row.reduce((a, c, i) => a + (c.spacerW || c.w || KU) + (i > 0 ? KG : 0), 0)
      )
    );
    const kbdH = rows.length * KH + (rows.length - 1) * KG;
    const showKbd = partMode !== "mouse";
    const showMouse =
      partMode === "mouse"
        ? true
        : partMode === "kbd"
          ? false
          : cfg.layout !== "compact-keys" && cfg.showMouse !== false;
    const ks = clamp((Number(cfg.keyboardScale ?? 100) || 100) / 100, 0.5, 2.0, 1.0);
    const ms = clamp((Number(cfg.mouseScale ?? 100) || 100) / 100, 0.5, 2.0, 1.0);
    const mouseH = rows.length <= 2 ? 98 : 118;
    const mouseW = Math.round((mouseH / 162) * 112);
    const mouseGap = clamp(cfg.mouseGap, 0, 180, 20);
    const kbdHalf = (kbdW / 2 + skewBleed) * ks;
    const mouseHalf = (mouseW / 2) * ms;

    let vw;
    let vh;
    if (showKbd && !showMouse) {
      const pad = Math.ceil(14 * Math.max(1, ks));
      vw = Math.ceil(pad * 2 + kbdHalf * 2);
      vh = Math.ceil(pad * 2 + kbdH * ks);
    } else if (!showKbd && showMouse) {
      const pad = Math.ceil(14 * Math.max(1, ms));
      vw = Math.ceil(pad * 2 + mouseHalf * 2);
      vh = Math.ceil(pad * 2 + mouseH * ms);
    } else {
      const padL = Math.ceil(24 * Math.max(1, ks));
      const padR = Math.ceil(24 * Math.max(1, showMouse ? ms : ks));
      const padY = Math.ceil(24 * Math.max(1, showMouse ? Math.max(ks, ms) : ks));
      const contentH = Math.max(kbdH * ks, showMouse ? mouseH * ms : 0);
      vw = Math.ceil(padL + kbdHalf * 2 + (showMouse ? mouseGap + mouseHalf * 2 : 0) + padR);
      vh = Math.ceil(padY * 2 + contentH);
    }

    const totalScale = clamp((Number(cfg.scale) || 100) / 100, 0.2, 2.0, 0.9);
    const dispW = Math.round(vw * totalScale);
    const dispH = Math.round(vh * totalScale);
    const apmExtra = cfg.showApm && partMode !== "mouse" ? 30 : 0;
    return {
      width: clamp(dispW + 12, 80, 1920, 440),
      height: clamp(dispH + apmExtra + 12, 60, 1080, 160),
    };
  }

  if (widget === "pulse") {
    const style = (stores.getStyle ? stores.getStyle("obs") : null) || {};
    const u = Math.round(
      clamp(style.fontSize, 36, 220, 68) * (clamp(style.scale, 50, 250, 100) / 100)
    );
    const padW = (style.bgAlpha ?? -1) <= 1 ? 0.32 : 0.60;
    const wUnits =
      padW +
      (style.showHeart !== false ? 1.78 : 0) +
      (style.showUnit !== false ? 2.68 : 1.95) +
      (style.showEcg !== false ? 3.11 : 0) +
      (style.showHeart !== false ? 0.14 : 0.06);
    const hUnits = (style.showHeart !== false ? 2.06 : 1.48) + ((style.bgAlpha ?? -1) <= 1 ? 0 : 0.16);
    return {
      width: clamp(Math.round(u * wUnits) + 12, 120, 1920, 560),
      height: clamp(Math.round(u * hUnits) + 12, 64, 1080, 152),
    };
  }

  if (widget === "cam-main" || widget === "cam-hand") {
    const slot = widget === "cam-hand" ? "hand" : "main";
    const cam = (stores.getCam ? stores.getCam(slot, "obs") : null) || {};
    if (cam.obsFit === "fill") return null;
    return {
      width: clamp(Math.round(Number(cam.w) || (slot === "hand" ? 380 : 640)), 120, 1920, 640),
      height: clamp(Math.round(Number(cam.h) || (slot === "hand" ? 285 : 360)), 90, 1080, 360),
    };
  }

  if (widget === "gear") {
    const gear = (stores.getGear ? stores.getGear("obs") : null) || {};
    const natW = clamp(gear.width, 220, 560, 360);
    const natH = gear.displayMode === "card" ? 196 : 48;
    const s = clamp(gear.scale, 25, 200, 100) / 100;
    return {
      width: clamp(Math.round(natW * s) + 16, 120, 1920, 380),
      height: clamp(Math.round(natH * s) + 16, 48, 1080, 64),
    };
  }

  return null;
}

function encodeMaskedWsFrame(opcode, payloadBuf) {
  const buf = Buffer.isBuffer(payloadBuf) ? payloadBuf : Buffer.from(String(payloadBuf), "utf8");
  const len = buf.length;
  const mask = crypto.randomBytes(4);
  let hdrLen;
  if (len <= 125) hdrLen = 2;
  else if (len <= 65535) hdrLen = 4;
  else hdrLen = 10;

  const out = Buffer.allocUnsafe(hdrLen + 4 + len);
  out[0] = 0x80 | (opcode & 0x0f);
  if (len <= 125) {
    out[1] = 0x80 | len;
  } else if (len <= 65535) {
    out[1] = 0x80 | 126;
    out.writeUInt16BE(len, 2);
  } else {
    out[1] = 0x80 | 127;
    out.writeBigUInt64BE(BigInt(len), 2);
  }
  mask.copy(out, hdrLen);
  const dataOff = hdrLen + 4;
  for (let i = 0; i < len; i++) {
    out[dataOff + i] = buf[i] ^ mask[i & 3];
  }
  return out;
}

function computeObsAuth(password, salt, challenge) {
  const secret = crypto.createHash("sha256").update(password + salt, "utf8").digest("base64");
  return crypto.createHash("sha256").update(secret + challenge, "utf8").digest("base64");
}

function openObsWsClient({ host, port, password }, onUnexpectedClose) {
  return new Promise((resolve, reject) => {
    const socket = net.createConnection({ host, port });
    let settled = false;
    let handshakeDone = false;
    let identified = false;
    let buf = EMPTY_BUF;
    let fragChunks = [];
    let fragOpcode = 0;
    let reqSeq = 0;
    const pendingReqs = new Map();

    const failAllPending = (err) => {
      for (const [, p] of pendingReqs) {
        clearTimeout(p.timer);
        p.reject(err);
      }
      pendingReqs.clear();
    };

    const cleanup = (err) => {
      failAllPending(err || new Error("OBS WebSocket 连接已断开"));
      if (!settled) {
        settled = true;
        reject(err || new Error("无法连接到 OBS WebSocket"));
      }
    };

    const timer = setTimeout(() => {
      socket.destroy();
      cleanup(new Error(`连接 OBS WebSocket (${host}:${port}) 超时，请确认 OBS 已开启 WebSocket 服务器`));
    }, 5000);

    const wsKey = crypto.randomBytes(16).toString("base64");
    socket.on("connect", () => {
      socket.setNoDelay(true);
      socket.write(
        `GET / HTTP/1.1\r\n` +
          `Host: ${host}:${port}\r\n` +
          `Upgrade: websocket\r\n` +
          `Connection: Upgrade\r\n` +
          `Sec-WebSocket-Key: ${wsKey}\r\n` +
          `Sec-WebSocket-Version: 13\r\n\r\n`
      );
    });

    function sendJson(obj) {
      if (socket.destroyed || !socket.writable) {
        throw new Error("OBS WebSocket 未连接");
      }
      socket.write(encodeMaskedWsFrame(0x1, Buffer.from(JSON.stringify(obj), "utf8")));
    }

    function handleObsPayload(text) {
      let msg;
      try {
        msg = JSON.parse(text);
      } catch {
        return;
      }
      const op = msg.op;
      const d = msg.d || {};
      if (op === 0) {
        const auth = d.authentication
          ? (() => {
              if (!password) {
                const err = new Error("OBS 开启了身份认证，请输入服务器密码");
                clearTimeout(timer);
                try { socket.write(encodeMaskedWsFrame(0x8, EMPTY_BUF)); } catch {}
                socket.destroy();
                cleanup(err);
                return null;
              }
              return computeObsAuth(password, d.authentication.salt, d.authentication.challenge);
            })()
          : undefined;
        if (d.authentication && !auth) return;
        const identify = { rpcVersion: 1, eventSubscriptions: 0 };
        if (auth) identify.authentication = auth;
        sendJson({ op: 1, d: identify });
      } else if (op === 2) {
        identified = true;
        clearTimeout(timer);
        if (!settled) {
          settled = true;
          resolve({
            rpcVersion: d.negotiatedRpcVersion || 1,
            request(requestType, requestData = {}) {
              return new Promise((resReq, rejReq) => {
                if (socket.destroyed || !identified) {
                  rejReq(new Error("OBS WebSocket 未连接"));
                  return;
                }
                const requestId = `oss-${++reqSeq}`;
                const t = setTimeout(() => {
                  pendingReqs.delete(requestId);
                  rejReq(new Error(`OBS 请求超时: ${requestType}`));
                }, 5000);
                pendingReqs.set(requestId, { resolve: resReq, reject: rejReq, timer: t });
                try {
                  sendJson({ op: 6, d: { requestType, requestId, requestData } });
                } catch (err) {
                  clearTimeout(t);
                  pendingReqs.delete(requestId);
                  rejReq(err);
                }
              });
            },
            close() {
              identified = false;
              try { socket.write(encodeMaskedWsFrame(0x8, EMPTY_BUF)); } catch {}
              try { socket.end(); } catch {}
              setTimeout(() => { try { socket.destroy(); } catch {} }, 80).unref?.();
            },
          });
        }
      } else if (op === 7) {
        const entry = pendingReqs.get(d.requestId);
        if (!entry) return;
        pendingReqs.delete(d.requestId);
        clearTimeout(entry.timer);
        const st = d.requestStatus || {};
        if (st.result) entry.resolve(d.responseData || {});
        else entry.reject(new Error(`OBS 返回错误 (${st.code || "?"}): ${st.comment || d.requestType}`));
      }
    }

    function drainFrames() {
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
          const m = readPos + offset;
          payload = Buffer.allocUnsafe(len);
          for (let i = 0; i < len; i++) payload[i] = buf[dataStart + i] ^ buf[m + (i & 3)];
        } else {
          payload = buf.subarray(dataStart, dataStart + len);
        }
        readPos = dataStart + len;

        if (opcode === 0x8) {
          const closeCode = payload.length >= 2 ? payload.readUInt16BE(0) : 1000;
          const errMsg = closeCode === 4009
            ? "OBS WebSocket 密码验证失败，请核对密码或关闭身份认证"
            : `OBS WebSocket 已关闭 (code=${closeCode})`;
          clearTimeout(timer);
          try { socket.end(); } catch {}
          cleanup(new Error(errMsg));
          if (identified && onUnexpectedClose) onUnexpectedClose(errMsg);
          identified = false;
          return;
        }
        if (opcode === 0x9) {
          try { socket.write(encodeMaskedWsFrame(0xa, payload)); } catch {}
          continue;
        }
        if (opcode === 0xa) continue;
        if (opcode === 0x1 || opcode === 0x2) {
          if (fin) {
            fragChunks = [];
            fragOpcode = 0;
            handleObsPayload(payload.toString("utf8"));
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
            handleObsPayload(full.toString("utf8"));
          }
        }
      }
      if (readPos >= totalLen) buf = EMPTY_BUF;
      else if (readPos > 0) buf = buf.subarray(readPos);
    }

    socket.on("data", (chunk) => {
      buf = buf.length === 0 ? chunk : Buffer.concat([buf, chunk]);
      if (!handshakeDone) {
        const hdrEnd = buf.indexOf("\r\n\r\n");
        if (hdrEnd === -1) return;
        const hdr = buf.subarray(0, hdrEnd).toString("utf8");
        buf = buf.subarray(hdrEnd + 4);
        if (!/^HTTP\/1\.1 101 /i.test(hdr)) {
          clearTimeout(timer);
          socket.destroy();
          cleanup(new Error("OBS WebSocket 握手失败，请确认端口为 4455 且已开启 WebSocket"));
          return;
        }
        handshakeDone = true;
      }
      drainFrames();
    });

    socket.on("error", (err) => {
      clearTimeout(timer);
      const msg = err?.code === "ECONNREFUSED"
        ? `无法连接 OBS WebSocket (${host}:${port})，请确认 OBS 已运行并开启 WebSocket 服务器`
        : `OBS WebSocket 连接错误: ${err?.message || err}`;
      cleanup(new Error(msg));
      if (identified && onUnexpectedClose) onUnexpectedClose(msg);
      identified = false;
    });

    socket.on("close", () => {
      clearTimeout(timer);
      const wasId = identified;
      identified = false;
      cleanup(new Error("OBS WebSocket 连接已关闭"));
      if (wasId && onUnexpectedClose) onUnexpectedClose("OBS WebSocket 连接已断开");
    });
  });
}

export function createObsSyncManager({
  historyDir,
  getServerPort,
  getStyle,
  getCam,
  getInput,
  getGear,
  disableAutoConnect = false,
}) {
  const configFile = path.join(historyDir, "obs-sync-config.json");
  let cfg = {
    enabled: false,
    host: "127.0.0.1",
    port: 4455,
    password: "",
    autoSync: true,
  };

  try {
    if (fs.existsSync(configFile)) {
      const parsed = JSON.parse(fs.readFileSync(configFile, "utf8"));
      if (parsed && typeof parsed === "object") {
        cfg = {
          enabled: typeof parsed.enabled === "boolean" ? parsed.enabled : false,
          host: sanitizeHost(parsed.host),
          port: Math.round(clamp(parsed.port, 1, 65535, 4455)),
          password: typeof parsed.password === "string" ? parsed.password.slice(0, 128) : "",
          autoSync: typeof parsed.autoSync === "boolean" ? parsed.autoSync : true,
        };
      }
    }
  } catch (err) {
    console.warn(`[OBS-SYNC] Load failed: ${err.message}`);
  }

  let client = null;
  let connectPromise = null;
  let syncQueue = Promise.resolve();
  let debounceTimer = null;
  let queuedWidget = null;
  let obsVersion = "";
  let lastError = "";
  let lastSyncAt = 0;
  let matchedSources = [];

  function saveConfig() {
    const tmp = `${configFile}.tmp`;
    try {
      fs.mkdirSync(historyDir, { recursive: true });
      fs.writeFileSync(tmp, JSON.stringify(cfg, null, 2), "utf8");
      fs.renameSync(tmp, configFile);
    } catch (err) {
      try { fs.unlinkSync(tmp); } catch {}
      console.warn(`[OBS-SYNC] Save failed: ${err.message}`);
    }
  }

  function disconnect(reason = "") {
    if (client) {
      const c = client;
      client = null;
      c.close();
    }
    obsVersion = "";
    if (reason) lastError = reason;
  }

  async function ensureConnected() {
    if (client) return client;
    if (connectPromise) return connectPromise;
    connectPromise = (async () => {
      try {
        const c = await openObsWsClient(
          { host: cfg.host, port: cfg.port, password: cfg.password },
          (msg) => {
            if (client === c) {
              client = null;
              obsVersion = "";
              lastError = msg || "OBS 连接已断开";
            }
          }
        );
        client = c;
        lastError = "";
        try {
          const ver = await c.request("GetVersion");
          obsVersion = ver?.obsVersion || ver?.obsWebSocketVersion || "";
        } catch {}
        return c;
      } catch (err) {
        lastError = err?.message || String(err);
        throw err;
      } finally {
        connectPromise = null;
      }
    })();
    return connectPromise;
  }

  function getStatus() {
    return {
      enabled: cfg.enabled,
      host: cfg.host,
      port: cfg.port,
      autoSync: cfg.autoSync,
      hasPassword: Boolean(cfg.password),
      connected: Boolean(client),
      obsVersion,
      lastError,
      lastSyncAt,
      matchedSources: matchedSources.map((s) => ({ ...s })),
    };
  }

  function runSerialized(fn) {
    const p = syncQueue.then(fn, fn);
    syncQueue = p.catch(() => {});
    return p;
  }

  async function performSync({ widget = null, resetTransform = false, autoConnect = true } = {}) {
    if (!client && !autoConnect && !cfg.enabled) {
      return { ok: false, error: "OBS 红框同步尚未启用", status: getStatus() };
    }
    let c;
    try {
      c = await ensureConnected();
    } catch (err) {
      return { ok: false, error: err?.message || String(err), status: getStatus() };
    }

    try {
      const port = getServerPort();
      const inputList = await c.request("GetInputList", { inputKind: "browser_source" });
      const inputs = Array.isArray(inputList?.inputs) ? inputList.inputs : [];
      const nextMatched = [];
      let updatedCount = 0;

      for (const item of inputs) {
        const inputName = item?.inputName;
        if (!inputName) continue;
        let settingsResp;
        try {
          settingsResp = await c.request("GetInputSettings", { inputName });
        } catch {
          continue;
        }
        const st = settingsResp?.inputSettings || {};
        const cls = classifyObsBrowserUrl(st.url, port);
        if (!cls) continue;

        const target = computeWidgetObsSize(
          cls.widget,
          { getStyle, getCam, getInput, getGear },
          cls.part
        );
        const curW = Number(st.width || 0);
        const curH = Number(st.height || 0);
        const rec = {
          inputName,
          widget: cls.widget,
          part: cls.part,
          currentW: curW,
          currentH: curH,
          targetW: target ? target.width : curW,
          targetH: target ? target.height : curH,
          synced: !target || (curW === target.width && curH === target.height),
        };
        if (target && (!widget || widget === cls.widget) && (curW !== target.width || curH !== target.height)) {
          await c.request("SetInputSettings", {
            inputName,
            inputSettings: { width: target.width, height: target.height },
            overlay: true,
          });
          rec.currentW = target.width;
          rec.currentH = target.height;
          rec.synced = true;
          updatedCount++;
        }
        nextMatched.push(rec);
      }

      matchedSources = nextMatched;

      let resetCount = 0;
      if (resetTransform && nextMatched.length > 0) {
        const matchedNames = new Set(
          nextMatched.filter((x) => !widget || x.widget === widget).map((x) => x.inputName)
        );
        const sceneResp = await c.request("GetSceneList");
        const scenes = Array.isArray(sceneResp?.scenes) ? sceneResp.scenes : [];
        for (const sc of scenes) {
          if (!sc?.sceneName) continue;
          const itemsResp = await c.request("GetSceneItemList", { sceneName: sc.sceneName });
          const scItems = Array.isArray(itemsResp?.sceneItems) ? itemsResp.sceneItems : [];
          for (const si of scItems) {
            if (!matchedNames.has(si?.sourceName) || typeof si.sceneItemId !== "number") continue;
            await c.request("SetSceneItemTransform", {
              sceneName: sc.sceneName,
              sceneItemId: si.sceneItemId,
              sceneItemTransform: {
                cropTop: 0,
                cropBottom: 0,
                cropLeft: 0,
                cropRight: 0,
                scaleX: 1,
                scaleY: 1,
              },
            });
            resetCount++;
          }
        }
      }

      lastError = "";
      lastSyncAt = Date.now();
      return { ok: true, updatedCount, resetCount, status: getStatus() };
    } catch (err) {
      lastError = err?.message || String(err);
      return { ok: false, error: lastError, status: getStatus() };
    }
  }

  function syncNow(opts = {}) {
    return runSerialized(() => performSync(opts));
  }

  async function updateConfig(raw) {
    if (!raw || typeof raw !== "object") {
      return { ok: false, error: "Invalid JSON", status: getStatus() };
    }
    const prevKey = `${cfg.host}:${cfg.port}:${cfg.password}`;
    const nextEnabled = typeof raw.enabled === "boolean" ? raw.enabled : cfg.enabled;
    const nextHost = raw.host !== undefined ? sanitizeHost(raw.host) : cfg.host;
    const nextPort = raw.port !== undefined ? Math.round(clamp(raw.port, 1, 65535, cfg.port)) : cfg.port;
    const nextAutoSync = typeof raw.autoSync === "boolean" ? raw.autoSync : cfg.autoSync;
    let nextPassword = cfg.password;
    if (raw.clearPassword === true) {
      nextPassword = "";
    } else if (typeof raw.password === "string" && raw.password.length > 0) {
      nextPassword = raw.password.slice(0, 128);
    } else if (raw.password === "" && raw.keepPassword !== true) {
      nextPassword = "";
    }

    cfg = {
      enabled: nextEnabled,
      host: nextHost,
      port: nextPort,
      password: nextPassword,
      autoSync: nextAutoSync,
    };
    saveConfig();

    const nextKey = `${cfg.host}:${cfg.port}:${cfg.password}`;
    if (!cfg.enabled) {
      disconnect();
      lastError = "";
      return { ok: true, status: getStatus() };
    }
    if (client && prevKey !== nextKey) disconnect();
    const sync = await syncNow({ resetTransform: raw.resetTransform === true, autoConnect: true });
    return { ok: sync.ok, error: sync.error || "", sync, status: sync.status };
  }

  function scheduleSync(widget = null) {
    if (!cfg.enabled || !cfg.autoSync) return;
    if (queuedWidget === null && widget !== null) queuedWidget = widget;
    else if (queuedWidget !== widget) queuedWidget = null;
    if (debounceTimer) clearTimeout(debounceTimer);
    debounceTimer = setTimeout(() => {
      const target = queuedWidget;
      debounceTimer = null;
      queuedWidget = null;
      void syncNow({ widget: target, autoConnect: true }).catch(() => {});
    }, 180);
    debounceTimer.unref?.();
  }

  function stop() {
    if (debounceTimer) {
      clearTimeout(debounceTimer);
      debounceTimer = null;
    }
    disconnect();
  }

  if (cfg.enabled && !disableAutoConnect) {
    const bootTimer = setTimeout(() => {
      void syncNow({ autoConnect: true }).catch(() => {});
    }, 600);
    bootTimer.unref?.();
  }

  return {
    getStatus,
    updateConfig,
    syncNow,
    scheduleSync,
    disconnect: () => {
      disconnect();
      lastError = "";
      return getStatus();
    },
    stop,
  };
}
