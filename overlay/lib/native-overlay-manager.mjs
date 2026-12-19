import fs from "node:fs";
import { spawn } from "node:child_process";

const ALLOWED_MODULES = new Set(["composite", "input", "pulse", "cam", "gear"]);
const ALLOWED_SLOTS = new Set(["main", "hand"]);

export function createNativeOverlayManager({
  binaryPath,
  portProvider,
  onStatusChange = null,
}) {
  let childProc = null;
  let activeModule = "composite";
  let activeSlot = "main";
  let activeSpout = false;
  let activeHeadless = false;
  let activeSpoutName = "OBS-Streamer-Suite";
  let startedAt = 0;
  let lastError = "";
  let cachedBinPresent = null;
  let cachedBinCheckedAt = 0;

  function isBinaryPresent() {
    const now = Date.now();
    if (cachedBinPresent !== null && now - cachedBinCheckedAt < 3000) {
      return cachedBinPresent;
    }
    cachedBinPresent = !!binaryPath && fs.existsSync(binaryPath);
    cachedBinCheckedAt = now;
    return cachedBinPresent;
  }

  function isRunning() {
    return !!childProc && childProc.exitCode === null && !childProc.killed;
  }

  function getStatus() {
    return {
      binaryPresent: isBinaryPresent(),
      running: isRunning(),
      pid: isRunning() ? childProc.pid : 0,
      module: activeModule,
      slot: activeSlot,
      spout: activeSpout,
      headless: activeHeadless,
      spoutName: activeSpoutName,
      startedAt: isRunning() ? startedAt : 0,
      lastError,
      enabled: process.env.DISABLE_NATIVE_OVERLAY !== "1",
    };
  }

  function notify() {
    if (typeof onStatusChange === "function") {
      try {
        onStatusChange(getStatus());
      } catch {}
    }
  }

  function stop() {
    if (!childProc) return getStatus();
    const proc = childProc;
    childProc = null;
    try {
      if (proc.exitCode === null && !proc.killed) {
        proc.kill();
      }
    } catch {}
    notify();
    return getStatus();
  }

  function start(opts = {}) {
    if (process.env.DISABLE_NATIVE_OVERLAY === "1") {
      lastError = "disabled by DISABLE_NATIVE_OVERLAY=1";
      return getStatus();
    }
    if (process.platform !== "win32") {
      lastError = "native D3D11 overlay only runs on Windows";
      return getStatus();
    }
    if (!isBinaryPresent()) {
      lastError = "suite-overlay.exe not built yet";
      return getStatus();
    }

    const reqMod = ALLOWED_MODULES.has(opts.module) ? opts.module : "composite";
    const reqSlot = ALLOWED_SLOTS.has(opts.slot) ? opts.slot : "main";
    const reqSpout = opts.spout === true || opts.headless === true;
    const reqHeadless = opts.headless === true;
    const reqSpoutName = (typeof opts.spoutName === "string" && opts.spoutName.trim())
      ? opts.spoutName.trim().slice(0, 64)
      : (reqMod === "composite" ? "OBS-Streamer-Suite" : (reqMod === "cam" && reqSlot === "hand" ? "OBS-Streamer-Suite-CamHand" : `OBS-Streamer-Suite-${reqMod}`));
    const width = Math.max(320, Math.min(3840, Math.round(Number(opts.width) || 1920)));
    const height = Math.max(240, Math.min(2160, Math.round(Number(opts.height) || 1080)));

    if (isRunning()) {
      if (activeModule === reqMod && activeSlot === reqSlot && activeSpout === reqSpout && activeHeadless === reqHeadless && activeSpoutName === reqSpoutName) {
        return getStatus();
      }
      stop();
    }

    activeModule = reqMod;
    activeSlot = reqSlot;
    activeSpout = reqSpout;
    activeHeadless = reqHeadless;
    activeSpoutName = reqSpoutName;
    lastError = "";

    const port = typeof portProvider === "function" ? (portProvider() || 3030) : 3030;
    const args = [
      "--module",
      reqMod,
      "--slot",
      reqSlot,
      "--port",
      String(port),
      "--width",
      String(width),
      "--height",
      String(height),
    ];
    if (opts.edit === true) args.push("--edit");
    if (reqSpout) args.push("--spout", "--spout-name", reqSpoutName);
    if (reqHeadless) args.push("--headless");

    try {
      const spawned = spawn(binaryPath, args, {
        windowsHide: true,
        stdio: ["ignore", "ignore", "pipe"],
      });
      childProc = spawned;
      startedAt = Date.now();
      let errBuf = "";
      spawned.stderr?.setEncoding("utf8");
      spawned.stderr?.on("data", (chunk) => {
        if (errBuf.length < 1024) errBuf += chunk;
      });
      spawned.on("error", (err) => {
        lastError = err?.message || "spawn error";
        if (childProc === spawned) childProc = null;
        notify();
      });
      spawned.on("exit", (code) => {
        if (code && code !== 0) {
          lastError = errBuf.trim() || `exited with code ${code}`;
        }
        if (childProc === spawned) childProc = null;
        notify();
      });
      notify();
    } catch (err) {
      lastError = err?.message || "failed to spawn suite-overlay.exe";
      childProc = null;
    }
    return getStatus();
  }

  return {
    start,
    stop,
    getStatus,
  };
}
