(function (root) {
  'use strict';

  function createHistoryController(opts) {
    var clamp = root.SuiteCore.clamp;
    var modalEl = document.getElementById('history-modal');
    if (!modalEl) return { open: function () {}, close: function () {}, recordLocalSample: function () {} };

    var subEl = document.getElementById('hist-sub');
    var svgEl = document.getElementById('hist-svg');
    var evListEl = document.getElementById('hist-events');
    var evTitleEl = document.getElementById('hist-ev-title');
    var hoverEl = document.getElementById('hist-hover-info');
    var spanEl = document.getElementById('hist-range-span');
    var winBadgeEl = document.getElementById('hist-win-badge');
    var prevBtn = document.getElementById('btn-hist-prev');
    var nextBtn = document.getElementById('btn-hist-next');
    var latestBtn = document.getElementById('btn-hist-latest');
    var unpinBtn = document.getElementById('btn-hist-unpin');
    var clearBtn = document.getElementById('btn-hist-clear');
    var autoBtn = document.getElementById('btn-hist-auto');

    var RANGES_MS = { '10m': 600000, '30m': 1800000, '1h': 3600000, '6h': 21600000 };
    var RANGE_LBL = { '10m': '10分钟', '30m': '30分钟', '1h': '1小时', '6h': '6小时', 'all': '全部' };
    var curRange = 'all';
    var windowEndMs = null;
    var evFilter = 'all';
    var autoRefresh = true;
    var autoTimer = null;
    var pinnedIdx = -1;
    var clearArmed = false;
    var clearArmTimer = null;
    var renderedPts = [];
    var renderBounds = null;
    var localSamples = [];

    function p2(n) { return (n < 10 ? '0' : '') + n; }
    function fmtTime(ts) { var d = new Date(ts); return p2(d.getHours()) + ':' + p2(d.getMinutes()) + ':' + p2(d.getSeconds()); }
    function fmtHm(ts) { var d = new Date(ts); return p2(d.getHours()) + ':' + p2(d.getMinutes()); }
    function tierCol(b) {
      var st = opts.getThresholds();
      return b >= st.high ? '#ff4655' : (b >= st.mid ? '#e879f9' : '#38bdf8');
    }
    function apiUrl(suffix) {
      var ep = opts.getEndpointBase();
      return ep ? ep + suffix : suffix;
    }

    function recordLocalSample(ts, bpm) {
      if (!bpm || bpm <= 0) return;
      var last = localSamples[localSamples.length - 1];
      if (last && ts - last.ts < 900) return;
      localSamples.push({ ts: ts, bpm: bpm });
      if (localSamples.length > 2400) localSamples.shift();
    }

    function localFallbackPayload(rangeKey, endMsParam) {
      var win = RANGES_MS[rangeKey] || null;
      var endMs = win ? (endMsParam || Date.now()) : (localSamples.length ? localSamples[localSamples.length - 1].ts : Date.now());
      var startMs = win ? (endMs - win) : (localSamples.length ? localSamples[0].ts : endMs);
      var pts = localSamples.filter(function (p) { return p.ts >= startMs && p.ts <= endMs; });
      if (!pts.length) {
        return { ok: true, range: rangeKey, totalCount: 0, earliestTs: 0, latestTs: 0, windowStart: startMs, windowEnd: endMs, summary: { count: 0, minBpm: 0, minTs: 0, maxBpm: 0, maxTs: 0, avgBpm: 0, lowPct: 0, midPct: 0, highPct: 0 }, points: [], events: [] };
      }
      var st = opts.getThresholds();
      var minB = 999, maxB = 0, minTs = 0, maxTs = 0, sum = 0, lo = 0, md = 0;
      pts.forEach(function (p) {
        sum += p.bpm;
        if (p.bpm < minB) { minB = p.bpm; minTs = p.ts; }
        if (p.bpm > maxB) { maxB = p.bpm; maxTs = p.ts; }
        if (p.bpm < st.mid) lo++; else if (p.bpm < st.high) md++;
      });
      var lp = Math.round((lo * 100) / pts.length), mp = Math.round((md * 100) / pts.length);
      return {
        ok: true, range: rangeKey, totalCount: localSamples.length, earliestTs: localSamples[0].ts, latestTs: localSamples[localSamples.length - 1].ts,
        windowStart: startMs, windowEnd: endMs,
        summary: { count: pts.length, minBpm: minB, minTs: minTs, maxBpm: maxB, maxTs: maxTs, avgBpm: Math.round(sum / pts.length), firstTs: pts[0].ts, lastTs: pts[pts.length - 1].ts, lowPct: lp, midPct: mp, highPct: Math.max(0, 100 - lp - mp) },
        points: pts, events: []
      };
    }

    function renderSvg(pts, wStart, wEnd, selectedIdx) {
      renderedPts = pts || [];
      if (!renderedPts.length) {
        renderBounds = null;
        svgEl.innerHTML = '<text x="380" y="114" fill="rgba(148,163,184,0.75)" font-size="13" font-weight="700" text-anchor="middle">当前时段暂无心率样本（开启演示或连接手环后自动记录）</text>';
        return;
      }
      var W = 760, H = 220, PL = 36, PR = 12, PT = 14, PB = 24, CW = W - PL - PR, CH = H - PT - PB;
      var minB = 260, maxB = 0;
      renderedPts.forEach(function (p) { if (p.bpm < minB) minB = p.bpm; if (p.bpm > maxB) maxB = p.bpm; });
      minB = Math.max(35, Math.floor((minB - 8) / 10) * 10);
      maxB = Math.min(220, Math.ceil((maxB + 8) / 10) * 10);
      if (maxB - minB < 30) maxB = minB + 30;
      var x0 = wStart || renderedPts[0].ts, x1 = Math.max(x0 + 1000, wEnd || renderedPts[renderedPts.length - 1].ts);
      var spanB = maxB - minB, tSpan = x1 - x0;
      var xOf = function (ts) { return PL + clamp((ts - x0) / tSpan, 0, 1) * CW; };
      var yOf = function (b) { return PT + CH - ((b - minB) / spanB) * CH; };
      renderBounds = { x0: x0, x1: x1, minB: minB, maxB: maxB, PL: PL, PR: PR, PT: PT, PB: PB, CW: CW, CH: CH, xOf: xOf, yOf: yOf };

      var out = ['<defs><linearGradient id="histAreaG" x1="0" y1="0" x2="0" y2="1"><stop offset="0%" stop-color="#38bdf8" stop-opacity="0.34"/><stop offset="100%" stop-color="#e879f9" stop-opacity="0.02"/></linearGradient></defs>'];
      [0, 0.5, 1].forEach(function (f) {
        var bVal = Math.round(minB + spanB * (1 - f)), y = yOf(bVal).toFixed(1);
        out.push('<line x1="' + PL + '" y1="' + y + '" x2="' + (W - PR) + '" y2="' + y + '" stroke="rgba(148,163,184,0.14)" stroke-dasharray="3 4"/>');
        out.push('<text x="' + (PL - 6) + '" y="' + (+y + 4) + '" fill="#94a3b8" font-size="10" text-anchor="end">' + bVal + '</text>');
      });

      var pathD = '', areaD = '';
      renderedPts.forEach(function (p, i) {
        var px = xOf(p.ts).toFixed(1), py = yOf(p.bpm).toFixed(1);
        pathD += (i === 0 ? 'M' : 'L') + px + ',' + py + ' ';
        areaD += (i === 0 ? 'M' + px + ',' + (PT + CH) + ' L' + px + ',' + py : ' L' + px + ',' + py);
      });
      areaD += ' L' + xOf(renderedPts[renderedPts.length - 1].ts).toFixed(1) + ',' + (PT + CH) + ' Z';
      out.push('<path d="' + areaD + '" fill="url(#histAreaG)"/>');
      out.push('<path d="' + pathD + '" fill="none" stroke="#38bdf8" stroke-width="2" stroke-linejoin="round"/>');
      [0, 0.5, 1].forEach(function (f) {
        var ts = x0 + tSpan * f;
        out.push('<text x="' + xOf(ts).toFixed(1) + '" y="' + (H - 6) + '" fill="#94a3b8" font-size="10" text-anchor="' + (f === 0 ? 'start' : (f === 1 ? 'end' : 'middle')) + '">' + fmtHm(ts) + '</text>');
      });
      if (selectedIdx >= 0 && selectedIdx < renderedPts.length) {
        var sp = renderedPts[selectedIdx], sx = xOf(sp.ts).toFixed(1), sy = yOf(sp.bpm).toFixed(1), col = tierCol(sp.bpm);
        out.push('<line x1="' + sx + '" y1="' + PT + '" x2="' + sx + '" y2="' + (PT + CH) + '" stroke="' + col + '" stroke-dasharray="3 3" stroke-opacity="0.7"/>');
        out.push('<circle cx="' + sx + '" cy="' + sy + '" r="4.5" fill="' + col + '" stroke="#fff" stroke-width="1.5"/>');
      }
      svgEl.innerHTML = out.join('');
    }

    function updateCursor(idx, pin) {
      if (idx < 0 || idx >= renderedPts.length) return;
      if (pin) pinnedIdx = idx;
      var pt = renderedPts[idx];
      if (hoverEl) hoverEl.textContent = fmtTime(pt.ts) + ' · ' + pt.bpm + ' BPM';
      if (unpinBtn) unpinBtn.style.display = pinnedIdx >= 0 ? 'inline-flex' : 'none';
      if (renderBounds) renderSvg(renderedPts, renderBounds.x0, renderBounds.x1, idx);
    }

    function renderDashboard(payload) {
      var s = payload.summary || {}, st = opts.getThresholds();
      document.getElementById('hs-min').textContent = s.minBpm > 0 ? String(s.minBpm) : '--';
      document.getElementById('hs-avg').textContent = s.avgBpm > 0 ? String(s.avgBpm) : '--';
      document.getElementById('hs-max').textContent = s.maxBpm > 0 ? String(s.maxBpm) : '--';
      document.getElementById('hs-cnt').textContent = String(s.count || 0);
      document.getElementById('hr-bar-low').style.width = (s.lowPct || 0) + '%';
      document.getElementById('hr-bar-mid').style.width = (s.midPct || 0) + '%';
      document.getElementById('hr-bar-high').style.width = (s.highPct || 0) + '%';
      document.getElementById('hr-lbl-low').textContent = '冷静 <' + st.mid + ': ' + (s.lowPct || 0) + '%';
      document.getElementById('hr-lbl-mid').textContent = '对枪 ' + st.mid + '-' + (st.high - 1) + ': ' + (s.midPct || 0) + '%';
      document.getElementById('hr-lbl-high').textContent = '爆表 ' + st.high + '+: ' + (s.highPct || 0) + '%';
      if (spanEl) spanEl.textContent = s.firstTs && s.lastTs ? (fmtHm(s.firstTs) + ' ~ ' + fmtHm(s.lastTs)) : '--';
      if (subEl) subEl.textContent = '总样本 ' + (payload.totalCount || 0) + ' · 当前窗口 ' + (s.count || 0) + ' 点';
      if (winBadgeEl) winBadgeEl.textContent = windowEndMs ? (fmtHm(payload.windowStart) + '~' + fmtHm(payload.windowEnd)) : (RANGE_LBL[curRange] || '全部');
      var canPan = !!RANGES_MS[curRange];
      if (prevBtn) prevBtn.disabled = !canPan;
      if (nextBtn) nextBtn.disabled = !canPan || !windowEndMs;
      if (latestBtn) latestBtn.style.display = windowEndMs ? 'inline-flex' : 'none';

      renderSvg(payload.points || [], payload.windowStart, payload.windowEnd, pinnedIdx);
      var evs = (payload.events || []).filter(function (e) {
        if (evFilter === 'tier') return String(e.kind || '').indexOf('TIER_') === 0;
        if (evFilter === 'peak') return e.kind === 'PEAK' || e.tier === 'high';
        return true;
      });
      if (evTitleEl) evTitleEl.textContent = '时间线事件 (' + evs.length + ')';
      if (evListEl) {
        evListEl.innerHTML = evs.length ? evs.map(function (ev) {
          return '<button type="button" class="hist-ev-item" data-ts="' + ev.ts + '" style="display:flex;justify-content:space-between;align-items:center;width:100%;padding:6px 10px;border-radius:8px;border:1px solid rgba(148,163,184,0.16);background:rgba(15,23,42,0.55);color:#e2e8f0;font-size:12px;cursor:pointer;"><span>' + root.SuiteCore.escHtml(ev.title) + '</span><span style="color:' + tierCol(ev.bpm) + ';font-weight:800;">' + ev.bpm + ' BPM · ' + fmtTime(ev.ts) + '</span></button>';
        }).join('') : '<div style="color:#94a3b8;font-size:12px;padding:8px;">暂无匹配事件</div>';
      }
    }

    function refresh() {
      var q = '/api/history?range=' + encodeURIComponent(curRange) + (windowEndMs ? ('&end=' + windowEndMs) : '');
      fetch(apiUrl(q), { cache: 'no-store' })
        .then(function (r) { if (!r.ok) throw new Error(); return r.json(); })
        .then(renderDashboard)
        .catch(function () { renderDashboard(localFallbackPayload(curRange, windowEndMs)); });
    }

    function syncTimer() {
      clearInterval(autoTimer);
      if (modalEl.classList.contains('open') && autoRefresh && !windowEndMs) {
        autoTimer = setInterval(refresh, 4000);
      }
    }

    function open() { modalEl.classList.add('open'); pinnedIdx = -1; refresh(); syncTimer(); }
    function close() { modalEl.classList.remove('open'); clearInterval(autoTimer); }

    document.getElementById('btn-hist-close')?.addEventListener('click', close);
    document.getElementById('btn-hist-refresh')?.addEventListener('click', refresh);
    autoBtn?.addEventListener('click', function () {
      autoRefresh = !autoRefresh;
      autoBtn.classList.toggle('active', autoRefresh);
      syncTimer();
    });
    document.getElementById('hist-ranges')?.addEventListener('click', function (e) {
      var b = e.target.closest('[data-range]');
      if (!b) return;
      curRange = b.dataset.range;
      windowEndMs = null; pinnedIdx = -1;
      document.querySelectorAll('#hist-ranges [data-range]').forEach(function (x) { x.classList.toggle('active', x === b); });
      refresh(); syncTimer();
    });
    document.getElementById('hist-ev-filters')?.addEventListener('click', function (e) {
      var b = e.target.closest('[data-ev-filter]');
      if (!b) return;
      evFilter = b.dataset.evFilter;
      document.querySelectorAll('#hist-ev-filters [data-ev-filter]').forEach(function (x) { x.classList.toggle('active', x === b); });
      refresh();
    });
    prevBtn?.addEventListener('click', function () {
      var span = RANGES_MS[curRange] || 600000;
      windowEndMs = (windowEndMs || Date.now()) - Math.round(span * 0.6);
      refresh(); syncTimer();
    });
    nextBtn?.addEventListener('click', function () {
      var span = RANGES_MS[curRange] || 600000;
      var nxt = (windowEndMs || Date.now()) + Math.round(span * 0.6);
      windowEndMs = nxt >= Date.now() - 10000 ? null : nxt;
      refresh(); syncTimer();
    });
    latestBtn?.addEventListener('click', function () { windowEndMs = null; refresh(); syncTimer(); });
    unpinBtn?.addEventListener('click', function () { pinnedIdx = -1; unpinBtn.style.display = 'none'; refresh(); });
    document.getElementById('btn-hist-export')?.addEventListener('click', function () {
      var rows = ['timestamp,iso,bpm'];
      renderedPts.forEach(function (p) { rows.push(p.ts + ',' + new Date(p.ts).toISOString() + ',' + p.bpm); });
      var a = document.createElement('a');
      a.href = URL.createObjectURL(new Blob([rows.join('\n')], { type: 'text/csv;charset=utf-8' }));
      a.download = 'miband-heartrate-' + curRange + '.csv';
      a.click();
    });
    clearBtn?.addEventListener('click', function () {
      if (!clearArmed) {
        clearArmed = true; clearBtn.textContent = '确认清空?';
        clearArmTimer = setTimeout(function () { clearArmed = false; clearBtn.textContent = '清空'; }, 2800);
        return;
      }
      clearTimeout(clearArmTimer); clearArmed = false; clearBtn.textContent = '清空';
      localSamples = [];
      fetch(apiUrl('/api/history/clear'), { method: 'POST' }).then(refresh).catch(refresh);
    });
    evListEl?.addEventListener('click', function (e) {
      var b = e.target.closest('[data-ts]');
      if (!b || !renderedPts.length) return;
      var target = Number(b.dataset.ts), best = 0, bestDist = Infinity;
      renderedPts.forEach(function (p, i) { var d = Math.abs(p.ts - target); if (d < bestDist) { bestDist = d; best = i; } });
      updateCursor(best, true);
    });
    svgEl?.addEventListener('click', function (e) {
      if (!renderBounds || !renderedPts.length) return;
      var rect = svgEl.getBoundingClientRect();
      var xSvg = ((e.clientX - rect.left) / Math.max(1, rect.width)) * 760;
      var frac = clamp((xSvg - renderBounds.PL) / renderBounds.CW, 0, 1);
      var tsTarget = renderBounds.x0 + frac * (renderBounds.x1 - renderBounds.x0);
      var best = 0, bestDist = Infinity;
      renderedPts.forEach(function (p, i) { var d = Math.abs(p.ts - tsTarget); if (d < bestDist) { bestDist = d; best = i; } });
      updateCursor(best, true);
    });

    return { open: open, close: close, recordLocalSample: recordLocalSample };
  }

  root.SuitePulseHistory = { createHistoryController: createHistoryController };
})(typeof window !== 'undefined' ? window : globalThis);
