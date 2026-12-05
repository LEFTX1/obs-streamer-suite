import fs from "node:fs";
import path from "node:path";

function lowerBoundTs(points, targetTs) {
  let lo = 0, hi = points.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (points[mid].ts < targetTs) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

function upperBoundTs(points, targetTs) {
  let lo = 0, hi = points.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (points[mid].ts <= targetTs) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

export function createHistoryStore({ historyDir, historyFile, maxPoints = 30000, getStyle }) {
  let points = [];
  let pendingRows = [];
  let diskRowCount = 0;
  let isFlushing = false;
  let epoch = 0;
  let cachedAllKey = "";
  let cachedAllJson = "";

  function tierOfBpm(bpm) {
    const st = getStyle();
    if (bpm >= (st?.highBpm ?? 105)) return "high";
    if (bpm >= (st?.midBpm ?? 92)) return "mid";
    return "low";
  }

  function invalidateCache() {
    cachedAllKey = "";
    cachedAllJson = "";
  }

  function load() {
    try {
      if (!fs.existsSync(historyFile)) return;
      const loaded = [];
      for (const line of fs.readFileSync(historyFile, "utf8").split(/\r?\n/)) {
        const t = line.trim();
        const comma = t.indexOf(",");
        if (comma <= 0) continue;
        const ts = Number(t.slice(0, comma));
        const bpm = Number(t.slice(comma + 1));
        if (Number.isFinite(ts) && ts > 0 && Number.isFinite(bpm) && bpm >= 20 && bpm <= 260) {
          loaded.push({ ts, bpm });
        }
      }
      diskRowCount = loaded.length;
      points = loaded.length > maxPoints ? loaded.slice(loaded.length - maxPoints) : loaded;
      console.log(`[HISTORY] Loaded ${points.length} persisted samples from ${historyFile}`);
    } catch (err) {
      console.warn(`[HISTORY WARN] failed to load: ${err.message}`);
    }
  }

  async function flushAsync() {
    if (isFlushing || pendingRows.length === 0) return;
    isFlushing = true;
    const ep = epoch;
    const rows = pendingRows.splice(0, pendingRows.length);
    try {
      await fs.promises.mkdir(historyDir, { recursive: true });
      if (ep !== epoch) return;
      if (diskRowCount + rows.length >= maxPoints + 2000) {
        const tmpPath = historyFile + ".tmp";
        await fs.promises.writeFile(tmpPath, points.map((p) => `${p.ts},${p.bpm}\n`).join(""), "utf8");
        if (ep !== epoch) {
          try { await fs.promises.unlink(tmpPath); } catch {}
          return;
        }
        await fs.promises.rename(tmpPath, historyFile);
        diskRowCount = points.length;
      } else {
        if (ep !== epoch) return;
        await fs.promises.appendFile(historyFile, rows.map((p) => `${p.ts},${p.bpm}\n`).join(""), "utf8");
        diskRowCount += rows.length;
      }
    } catch (err) {
      console.warn(`[HISTORY WARN] async flush failed: ${err.message}`);
    } finally {
      isFlushing = false;
    }
  }

  function flushSync() {
    if (pendingRows.length === 0) return;
    const rows = pendingRows.splice(0, pendingRows.length);
    try {
      fs.mkdirSync(historyDir, { recursive: true });
      if (diskRowCount + rows.length >= maxPoints + 2000) {
        fs.writeFileSync(historyFile, points.map((p) => `${p.ts},${p.bpm}\n`).join(""), "utf8");
        diskRowCount = points.length;
      } else {
        fs.appendFileSync(historyFile, rows.map((p) => `${p.ts},${p.bpm}\n`).join(""), "utf8");
        diskRowCount += rows.length;
      }
    } catch (err) {
      console.warn(`[HISTORY WARN] flush failed: ${err.message}`);
    }
  }

  function append(ts, bpm) {
    if (!Number.isFinite(ts) || ts <= 0 || !Number.isFinite(bpm) || bpm <= 0) return;
    const pt = { ts, bpm };
    points.push(pt);
    pendingRows.push(pt);
    if (points.length > maxPoints) points.splice(0, points.length - maxPoints);
    if (pendingRows.length >= 20) void flushAsync();
  }

  function clear() {
    epoch++;
    points = [];
    pendingRows = [];
    diskRowCount = 0;
    invalidateCache();
    try { if (fs.existsSync(historyFile)) fs.unlinkSync(historyFile); } catch {}
  }

  function queryPayload(rangeKey = "all", maxOutputPoints = 420, endMsParam = null) {
    const nowMs = Date.now();
    const norm = String(rangeKey || "all").trim().toLowerCase();
    const rangeMap = { "10m": 600000, "30m": 1800000, "1h": 3600000, "6h": 21600000 };
    const winMs = rangeMap[norm] || null;
    const totalCount = points.length;
    const earliestTs = totalCount > 0 ? points[0].ts : 0;
    const latestTs = totalCount > 0 ? points[totalCount - 1].ts : 0;

    let windowEnd = winMs ? (Number.isFinite(endMsParam) && endMsParam > 0 ? Math.min(endMsParam, nowMs) : nowMs) : latestTs;
    let windowStart = winMs ? windowEnd - winMs : earliestTs;
    const startIdx = winMs ? lowerBoundTs(points, windowStart) : 0;
    const endIdx = winMs ? upperBoundTs(points, windowEnd) : totalCount;
    const total = Math.max(0, endIdx - startIdx);

    if (total === 0) {
      return {
        ok: true, range: norm, totalCount, earliestTs, latestTs, windowStart, windowEnd,
        summary: { count: 0, minBpm: 0, minTs: 0, maxBpm: 0, maxTs: 0, avgBpm: 0, firstTs: 0, lastTs: 0, lowPct: 0, midPct: 0, highPct: 0 },
        points: [], events: [],
      };
    }

    let minBpm = Infinity, minTs = 0, maxBpm = -Infinity, maxTs = 0, sum = 0, low = 0, mid = 0;
    for (let i = startIdx; i < endIdx; i++) {
      const p = points[i];
      sum += p.bpm;
      if (p.bpm < minBpm) { minBpm = p.bpm; minTs = p.ts; }
      if (p.bpm > maxBpm) { maxBpm = p.bpm; maxTs = p.ts; }
      const t = tierOfBpm(p.bpm);
      if (t === "low") low++;
      else if (t === "mid") mid++;
    }
    const lowPct = Math.round((low * 100) / total);
    const midPct = Math.round((mid * 100) / total);
    const highPct = Math.max(0, 100 - lowPct - midPct);
    const summary = {
      count: total, minBpm, minTs, maxBpm, maxTs, avgBpm: Math.round(sum / total),
      firstTs: points[startIdx].ts, lastTs: points[endIdx - 1].ts, lowPct, midPct, highPct,
    };

    let curve;
    if (total > maxOutputPoints && maxOutputPoints >= 4) {
      const buckets = Math.max(1, Math.floor(maxOutputPoints / 2));
      curve = [];
      for (let b = 0; b < buckets; b++) {
        const bStart = startIdx + Math.floor((b * total) / buckets);
        const bEnd = startIdx + Math.min(total, Math.floor(((b + 1) * total) / buckets));
        if (bStart >= bEnd) continue;
        let mn = points[bStart], mx = points[bStart];
        for (let i = bStart + 1; i < bEnd; i++) {
          if (points[i].bpm < mn.bpm) mn = points[i];
          if (points[i].bpm > mx.bpm) mx = points[i];
        }
        if (mn === mx || mn.ts === mx.ts) curve.push(mn);
        else if (mn.ts < mx.ts) { curve.push(mn, mx); }
        else { curve.push(mx, mn); }
      }
      const lastPt = points[endIdx - 1];
      if (!curve.length || curve[curve.length - 1].ts !== lastPt.ts) curve.push(lastPt);
    } else {
      curve = points.slice(startIdx, endIdx);
    }

    const st = getStyle();
    const midTh = st?.midBpm ?? 92;
    const highTh = st?.highBpm ?? 105;
    const crosses = (bpm, curT, nxtT) => {
      if (nxtT === curT) return false;
      if (curT === "low" && nxtT === "mid") return bpm >= midTh + 2;
      if (curT === "mid" && nxtT === "low") return bpm <= midTh - 3;
      if (nxtT === "high") return bpm >= highTh + 1;
      if (curT === "high") return bpm <= highTh - 3;
      return true;
    };

    const events = [];
    const firstPt = points[startIdx];
    events.push({ ts: firstPt.ts, bpm: firstPt.bpm, tier: tierOfBpm(firstPt.bpm), kind: "START", title: "开始采集" });
    let prevTier = tierOfBpm(firstPt.bpm);
    let pendingTier = null, pendingCount = 0;
    let lastTransTs = firstPt.ts, lastCheckTs = firstPt.ts;
    let addedPeak = firstPt.ts === summary.maxTs, addedMin = firstPt.ts === summary.minTs;

    for (let i = startIdx + 1; i < endIdx; i++) {
      const prevPt = points[i - 1], p = points[i], t = tierOfBpm(p.bpm);
      const gapMs = p.ts - prevPt.ts;
      if (gapMs > 30000) {
        events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: "RESUME", title: `中断 ${Math.round(gapMs / 1000)}s 后恢复采集` });
        prevTier = t; pendingTier = null; pendingCount = 0; lastCheckTs = p.ts;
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
        pendingCount = t === pendingTier ? pendingCount + 1 : 1;
        pendingTier = t;
        if ((crosses(p.bpm, prevTier, t) || pendingCount >= 2) && p.ts - lastTransTs >= 10000) {
          lastTransTs = p.ts; lastCheckTs = p.ts;
          const title = t === "high" ? "进入高能爆表" : (t === "mid" ? (prevTier === "low" ? "进入对枪升温" : "回落至对枪区") : "回落冷静区间");
          events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: `TIER_${t.toUpperCase()}`, title });
          prevTier = t; pendingTier = null; pendingCount = 0;
        }
      } else {
        pendingTier = null; pendingCount = 0;
        if (p.ts - lastCheckTs >= 300000) {
          lastCheckTs = p.ts;
          events.push({ ts: p.ts, bpm: p.bpm, tier: t, kind: "TICK", title: "持续记录中" });
        }
      }
    }
    const tailPt = points[endIdx - 1];
    if (events[events.length - 1]?.ts !== tailPt.ts) {
      events.push({ ts: tailPt.ts, bpm: tailPt.bpm, tier: tierOfBpm(tailPt.bpm), kind: "LATEST", title: "最新心率" });
    }
    events.sort((a, b) => b.ts - a.ts);
    return {
      ok: true, range: norm, totalCount, earliestTs, latestTs, windowStart, windowEnd,
      summary, points: curve, events: events.slice(0, 60),
    };
  }

  function queryJsonCached(rangeKey = "all", maxOutputPoints = 420, endMsParam = null) {
    const norm = String(rangeKey || "all").trim().toLowerCase();
    if (norm === "all" && maxOutputPoints === 420 && (!endMsParam || !Number.isFinite(endMsParam))) {
      const tailTs = points.length > 0 ? points[points.length - 1].ts : 0;
      const st = getStyle();
      const key = `${epoch}:${points.length}:${tailTs}:${st?.midBpm ?? 92}:${st?.highBpm ?? 105}`;
      if (key === cachedAllKey && cachedAllJson) return cachedAllJson;
      cachedAllJson = JSON.stringify(queryPayload(norm, maxOutputPoints, endMsParam));
      cachedAllKey = key;
      return cachedAllJson;
    }
    return JSON.stringify(queryPayload(norm, maxOutputPoints, endMsParam));
  }

  return { load, flushAsync, flushSync, append, clear, queryJsonCached };
}
