(function (root) {
  'use strict';

  var C = root.SuiteCore;
  var DESIGN = root.SUITE_DESIGN;

  function chamferSkewPath(x, y, w, h, halfSkew, ch) {
    var tlx = +(x + halfSkew).toFixed(2), trx = +(x + w + halfSkew).toFixed(2);
    var brx = +(x + w - halfSkew).toFixed(2), blx = +(x - halfSkew).toFixed(2);
    var yt = +y.toFixed(2), yb = +(y + h).toFixed(2);
    var c = Math.min(ch || DESIGN.materials.keyChamferPx, Math.min(w, h) * 0.22);
    var dx = -(halfSkew * 2), len = Math.hypot(dx, h) || 1;
    var sx = (dx / len) * c, sy = (h / len) * c;
    return [
      'M', +(tlx + c).toFixed(2), yt, 'L', +(trx - c).toFixed(2), yt,
      'L', +(trx + sx).toFixed(2), +(yt + sy).toFixed(2), 'L', +(brx - sx).toFixed(2), +(yb - sy).toFixed(2),
      'L', +(brx - c).toFixed(2), yb, 'L', +(blx + c).toFixed(2), yb,
      'L', +(blx - sx).toFixed(2), +(yb - sy).toFixed(2), 'L', +(tlx + sx).toFixed(2), +(yt + sy).toFixed(2), 'Z'
    ].join(' ');
  }

  // ==================== 1. CAM FRAME (Unified OBS + Stage) ====================
  function buildCamPath(x, y, w, h, cornerType, cs) {
    var cut = Math.min(cs, w * 0.22, h * 0.22);
    if (cornerType === 'sharp' || cut <= 1) {
      return 'M ' + x + ',' + y + ' L ' + (x + w) + ',' + y + ' L ' + (x + w) + ',' + (y + h) + ' L ' + x + ',' + (y + h) + ' Z';
    }
    if (cornerType === 'round') {
      var r = cut;
      return 'M ' + (x + r) + ',' + y + ' L ' + (x + w - r) + ',' + y + ' A ' + r + ',' + r + ' 0 0 1 ' + (x + w) + ',' + (y + r) +
        ' L ' + (x + w) + ',' + (y + h - r) + ' A ' + r + ',' + r + ' 0 0 1 ' + (x + w - r) + ',' + (y + h) +
        ' L ' + (x + r) + ',' + (y + h) + ' A ' + r + ',' + r + ' 0 0 1 ' + x + ',' + (y + h - r) +
        ' L ' + x + ',' + (y + r) + ' A ' + r + ',' + r + ' 0 0 1 ' + (x + r) + ',' + y + ' Z';
    }
    var c1 = cut, c2 = Math.round(cut * 0.62);
    return 'M ' + (x + c1) + ',' + y + ' L ' + (x + w - c2) + ',' + y + ' L ' + (x + w) + ',' + (y + c2) +
      ' L ' + (x + w) + ',' + (y + h - c1) + ' L ' + (x + w - c1) + ',' + (y + h) + ' L ' + (x + c2) + ',' + (y + h) +
      ' L ' + x + ',' + (y + h - c2) + ' L ' + x + ',' + (y + c1) + ' Z';
  }

  function effectiveCamColors(cfg, pulseSnap, pulseStyle) {
    var stale = !pulseSnap || pulseSnap.stale === true || !(pulseSnap.bpm > 0);
    var bpm = pulseSnap ? Number(pulseSnap.bpm || pulseSnap.heart_rate || 0) : 0;
    if (cfg.bpmSync && !stale && bpm > 0) {
      var hr = C.resolveHrTier(bpm, pulseStyle, false, cfg.c2 || '#ff4d6d');
      return { c1: hr.camC1, c2: hr.camC2, speed: hr.camSpeedSec + 's', bpmTag: bpm + ' BPM' };
    }
    return { c1: cfg.c1, c2: cfg.c2, speed: '4.2s', bpmTag: '' };
  }

  function renderCamFrameSvg(cfg, opts) {
    var W = Math.max(120, Math.round((opts && opts.W) || cfg.w || 640));
    var H = Math.max(80, Math.round((opts && opts.H) || cfg.h || 360));
    var sMul = (opts && opts.strokeScale) || 1;
    var forExport = !!(opts && opts.forExport);
    var T = C.clamp((Number(cfg.thick) || 6) * sMul, 2, 72);
    var btVal = C.clamp(Math.max(2.8, T * 0.52), 2.8, 12);
    var bOff = Math.ceil(btVal * 0.5);
    var minPad = cfg.showBrackets ? (bOff + btVal * 0.5 + T * 0.5 + 3) : (T * 0.5 + 3);
    var pad = Math.round(C.clamp(minPad, 6, Math.min(W, H) * 0.24));
    var fw = Math.max(40, W - pad * 2), fh = Math.max(40, H - pad * 2);
    var cs = Math.round(C.clamp((Number(cfg.cornerSize) || 18) * sMul, 4, Math.min(fw, fh) * 0.24));
    var cols = effectiveCamColors(cfg, opts && opts.pulseSnap, opts && opts.pulseStyle);
    var c1 = cols.c1, c2 = cols.c2;
    var gid = (opts && opts.gradPrefix) || 'ytCam';

    var outerD = buildCamPath(pad, pad, fw, fh, cfg.corner, cs);
    var innerInset = T * 0.52 + 2.5;
    var innerD = buildCamPath(pad + innerInset, pad + innerInset, Math.max(20, fw - innerInset * 2), Math.max(20, fh - innerInset * 2), cfg.corner, Math.max(2, cs - 3));
    var out = [
      '<defs><linearGradient id="' + gid + 'Rim" x1="0%" y1="0%" x2="100%" y2="100%"><stop offset="0%" stop-color="' + c1 + '"/><stop offset="52%" stop-color="' + c2 + '"/><stop offset="100%" stop-color="' + c1 + '"/></linearGradient>',
      '<linearGradient id="' + gid + 'Carbon" x1="0%" y1="0%" x2="100%" y2="0%"><stop offset="0%" stop-color="#111319" stop-opacity="0.96"/><stop offset="100%" stop-color="#1a1d26" stop-opacity="0.94"/></linearGradient></defs>'
    ];

    if ((cfg.glow || 0) > 0) {
      var gf = cfg.glow / 100;
      DESIGN.cam.haloLayers.forEach(function (hl, idx) {
        var col = idx === 0 ? c2 : c1;
        out.push('<path d="' + outerD + '" fill="none" stroke="' + col + '" stroke-opacity="' + (hl[1] * gf).toFixed(3) + '" stroke-width="' + (T + hl[0] * gf).toFixed(1) + '" stroke-linejoin="round"/>');
      });
    }

    out.push('<path d="' + outerD + '" fill="none" stroke="' + DESIGN.materials.shadowColor + '" stroke-opacity="0.55" stroke-width="' + (T + 5.0).toFixed(1) + '" stroke-linejoin="round" transform="translate(' + DESIGN.cam.shadowOffset[0] + ',' + DESIGN.cam.shadowOffset[1] + ')"/>');
    out.push('<path d="' + outerD + '" fill="none" stroke="#090b10" stroke-opacity="0.90" stroke-width="' + (T + 3.5).toFixed(1) + '" stroke-linejoin="round"/>');
    out.push('<path d="' + outerD + '" fill="none" stroke="url(#' + gid + 'Rim)" stroke-width="' + T.toFixed(1) + '" stroke-linejoin="round"/>');

    if (cfg.corner !== 'round') {
      out.push('<path d="' + innerD + '" fill="none" stroke="rgba(2,4,10,0.50)" stroke-width="1.2" transform="translate(0.8,0.8)"/>');
      out.push('<path d="' + innerD + '" fill="none" stroke="rgba(255,255,255,0.38)" stroke-width="1"/>');
    } else {
      out.push('<path d="' + innerD + '" fill="none" stroke="rgba(255,255,255,0.28)" stroke-width="1"/>');
    }

    if (cfg.showBrackets && !forExport) {
      var sheenW = C.clamp(Math.max(1.8, T * 0.34), 1.8, 6.0).toFixed(1);
      var sheenHalf = Math.min(fw * 0.24, Math.max(48, fw * 0.16));
      var midX = pad + fw * 0.5;
      out.push('<line x1="' + (midX - sheenHalf).toFixed(1) + '" y1="' + pad + '" x2="' + (midX + sheenHalf).toFixed(1) + '" y2="' + pad + '" stroke="#ffffff" stroke-opacity="0.48" stroke-width="' + sheenW + '" stroke-linecap="round"/>');
    }

    if (cfg.showBrackets) {
      var arm = Math.round(C.clamp(Math.min(fw, fh) * 0.14, 18, 44));
      var bw = W - bOff * 2, bh = H - bOff * 2, bt = btVal.toFixed(1), acOff = bOff + Math.max(3.5, btVal * 0.5 + 1.5);
      var brk = [
        'M ' + bOff + ',' + (bOff + arm) + ' L ' + bOff + ',' + bOff + ' L ' + (bOff + arm) + ',' + bOff,
        'M ' + (bOff + bw - arm) + ',' + bOff + ' L ' + (bOff + bw) + ',' + bOff + ' L ' + (bOff + bw) + ',' + (bOff + arm),
        'M ' + (bOff + bw) + ',' + (bOff + bh - arm) + ' L ' + (bOff + bw) + ',' + (bOff + bh) + ' L ' + (bOff + bw - arm) + ',' + (bOff + bh),
        'M ' + (bOff + arm) + ',' + (bOff + bh) + ' L ' + bOff + ',' + (bOff + bh) + ' L ' + bOff + ',' + (bOff + bh - arm)
      ];
      out.push('<path d="' + brk.join(' ') + '" fill="none" stroke="#f8fafc" stroke-opacity="0.94" stroke-width="' + bt + '" stroke-linecap="square" stroke-linejoin="miter"/>');
      out.push('<path d="M ' + acOff + ',' + (bOff + arm * 0.55) + ' L ' + acOff + ',' + acOff + ' L ' + (bOff + arm * 0.55) + ',' + acOff + '" fill="none" stroke="' + c1 + '" stroke-width="2"/>');
      out.push('<path d="M ' + (bOff + bw - arm * 0.55) + ',' + (bOff + bh - (acOff - bOff)) + ' L ' + (bOff + bw - (acOff - bOff)) + ',' + (bOff + bh - (acOff - bOff)) + ' L ' + (bOff + bw - (acOff - bOff)) + ',' + (bOff + bh - arm * 0.55) + '" fill="none" stroke="' + c2 + '" stroke-width="2"/>');
      if (cfg.corner !== 'round') {
        [[bOff + 5, bOff + 5], [W - bOff - 5, bOff + 5], [bOff + 5, H - bOff - 5], [W - bOff - 5, H - bOff - 5]].forEach(function (rp) {
          out.push('<circle cx="' + rp[0].toFixed(1) + '" cy="' + rp[1].toFixed(1) + '" r="' + DESIGN.cam.rivetRadii[0] + '" fill="rgba(4,7,16,0.82)"/>');
          out.push('<circle cx="' + rp[0].toFixed(1) + '" cy="' + rp[1].toFixed(1) + '" r="' + DESIGN.cam.rivetRadii[1] + '" fill="rgba(245,250,255,0.90)"/>');
        });
      }
    }

    var liveDotGeom = null, liveDotPos = null;
    var bPos = cfg.badgePos || 'tl', edgeOff = Math.max(12, cs * 0.72);
    if (cfg.showLive) {
      var ph = Math.round(C.clamp(22 + Math.max(0, T - 10) * 0.24, 22, 28)), pw = 68;
      var lx = (bPos === 'tr' || bPos === 'br') ? (pad + fw - pw - edgeOff) : (pad + edgeOff);
      var ly = (bPos === 'bl' || bPos === 'br') ? Math.min(H - ph - 1, pad + fh - Math.round(ph / 2)) : Math.max(1, pad - Math.round(ph / 2));
      var dotX = lx + 13, dotY = ly + ph / 2;
      liveDotPos = { x: dotX, y: dotY };
      liveDotGeom = { leftPct: (dotX / W) * 100, topPct: (dotY / H) * 100, wPct: (7.2 / W) * 100, hPct: (7.2 / H) * 100 };
      out.push('<g><rect x="' + lx + '" y="' + ly + '" width="' + pw + '" height="' + ph + '" rx="6" fill="' + c1 + '" stroke="#0f1118" stroke-width="2"/>');
      out.push('<rect x="' + (lx + 2) + '" y="' + (ly + 1.5) + '" width="' + (pw - 4) + '" height="' + (ph * 0.42).toFixed(1) + '" rx="4" fill="rgba(255,255,255,0.24)"/>');
      if (forExport) out.push('<circle cx="' + dotX + '" cy="' + dotY + '" r="3.6" fill="#ffffff"/>');
      out.push('<text x="' + (lx + 24) + '" y="' + (ly + ph / 2 + 4.2) + '" fill="#ffffff" font-size="11.5" font-weight="900" font-family="Bahnschrift, Segoe UI, sans-serif" letter-spacing="1.2">LIVE</text></g>');
    }

    var fxBarKnob = null;
    if (cfg.showBar && fw > 160) {
      var bx0 = pad + Math.max(24, cs + 14), bx1 = pad + fw - Math.max(24, cs + 14);
      if (cfg.tag && cfg.tag.trim()) bx1 = Math.min(bx1, pad + fw - 148);
      if (bx1 > bx0 + 48) {
        var by = pad + fh, barH = C.clamp(Math.max(3.6, T * 0.34), 3.6, 10), knobR = C.clamp(Math.max(4.6, T * 0.38), 4.6, 11);
        var bSpan = bx1 - bx0, activeLen = Math.round(bSpan * 0.72);
        fxBarKnob = { x0: bx0, len: activeLen, y: by, r: knobR };
        out.push('<rect x="' + (bx0 - 2) + '" y="' + (by - barH / 2 - 2).toFixed(1) + '" width="' + (bSpan + 4) + '" height="' + (barH + 4).toFixed(1) + '" rx="' + ((barH + 4) / 2).toFixed(1) + '" fill="#090b10" fill-opacity="0.88"/>');
        out.push('<rect x="' + bx0 + '" y="' + (by - barH / 2).toFixed(1) + '" width="' + bSpan + '" height="' + barH.toFixed(1) + '" rx="' + (barH / 2).toFixed(1) + '" fill="rgba(255,255,255,0.28)"/>');
        out.push('<rect x="' + bx0 + '" y="' + (by - barH / 2).toFixed(1) + '" width="' + activeLen + '" height="' + barH.toFixed(1) + '" rx="' + (barH / 2).toFixed(1) + '" fill="' + c1 + '"/>');
        out.push('<circle cx="' + (bx0 + activeLen) + '" cy="' + by + '" r="' + knobR.toFixed(1) + '" fill="' + c1 + '" stroke="#ffffff" stroke-width="1.8"/>');
      }
    }

    var tagStr = (cfg.tag || '').trim();
    var displayTag = cols.bpmTag ? (tagStr ? (tagStr + ' · ' + cols.bpmTag) : cols.bpmTag) : tagStr;
    if (displayTag) {
      var tw = Math.max(76, Math.min(fw * 0.56, displayTag.length * 8.2 + 26));
      var th = Math.round(C.clamp(23 + Math.max(0, T - 10) * 0.22, 23, 29));
      var tx = (cfg.showLive && bPos === 'br') ? (pad + Math.max(12, cs * 0.65)) : (pad + fw - tw - Math.max(12, cs * 0.65));
      var ty = Math.min(H - th - 1, pad + fh - Math.round(th / 2));
      var plateD = 'M ' + (tx + 7) + ',' + ty + ' L ' + (tx + tw) + ',' + ty + ' L ' + (tx + tw - 7) + ',' + (ty + th) + ' L ' + tx + ',' + (ty + th) + ' Z';
      out.push('<g id="cam-tag-group"><path id="cam-tag-plate" d="' + plateD + '" fill="url(#' + gid + 'Carbon)" stroke="' + c1 + '" stroke-width="1.8"/>');
      out.push('<rect id="cam-tag-accent" x="' + (tx + 8) + '" y="' + (ty + 6) + '" width="3" height="' + (th - 12) + '" rx="1.5" fill="' + c1 + '"/>');
      out.push('<line x1="' + (tx + 8) + '" y1="' + (ty + 1.2) + '" x2="' + (tx + tw - 4) + '" y2="' + (ty + 1.2) + '" stroke="rgba(255,255,255,0.38)" stroke-width="1"/>');
      out.push('<text id="cam-tag-text" x="' + (tx + tw / 2 + 2) + '" y="' + (ty + th / 2 + 4.0) + '" fill="#f8fafc" font-size="11" font-weight="800" font-family="Bahnschrift, Segoe UI, Microsoft YaHei, sans-serif" letter-spacing="0.9" text-anchor="middle">' + C.escXml(displayTag) + '</text></g>');
    }

    return {
      markup: out.join(''),
      liveDotGeom: liveDotGeom,
      fxGeom: { W: W, H: H, pad: pad, fw: fw, fh: fh, cs: cs, T: T, corner: cfg.corner, c1: c1, c2: c2, glow: cfg.glow || 0, liveDot: liveDotPos, bar: fxBarKnob, speedSec: parseFloat(cols.speed) || 4.2 }
    };
  }

  function createCamFxController(canvasEl, boxEl) {
    var ctx = canvasEl ? canvasEl.getContext('2d') : null;
    var geom = null, rafId = 0, heat = 0;

    function samplePerimeterPt(u, g) {
      var x = g.pad, y = g.pad, w = g.fw, h = g.fh, p = ((u % 1) + 1) % 1;
      var d = p * 2 * (w + h), px, py;
      if (d <= w) { px = x + d; py = y; }
      else if (d <= w + h) { px = x + w; py = y + (d - w); }
      else if (d <= 2 * w + h) { px = x + w - (d - w - h); py = y + h; }
      else { px = x; py = y + h - (d - 2 * w - h); }
      if (g.corner === 'chamfer' || g.corner === 'round') {
        var c = Math.min(g.cs, w * 0.22, h * 0.22);
        var dxL = px - x, dxR = (x + w) - px, dyT = py - y, dyB = (y + h) - py;
        var mx = Math.min(dxL, dxR), my = Math.min(dyT, dyB);
        if (mx + my < c) {
          var push = (c - (mx + my)) * 0.5;
          px += (dxL < dxR ? push : -push); py += (dyT < dyB ? push : -push);
        }
      }
      return [px, py];
    }

    function tick(now) {
      rafId = 0;
      if (!ctx || !canvasEl || !geom || document.hidden) return;
      var g = geom;
      if (g.glow <= 0 && heat <= 0.01) { ctx.clearRect(0, 0, canvasEl.width, canvasEl.height); return; }
      var rect = boxEl ? boxEl.getBoundingClientRect() : { width: g.W, height: g.H };
      var dpr = Math.min(2, window.devicePixelRatio || 1);
      var pw = Math.max(1, Math.round((rect.width || g.W) * dpr)), ph = Math.max(1, Math.round((rect.height || g.H) * dpr));
      if (canvasEl.width !== pw || canvasEl.height !== ph) { canvasEl.width = pw; canvasEl.height = ph; }
      ctx.setTransform(pw / g.W, 0, 0, ph / g.H, 0, 0);
      ctx.clearRect(0, 0, g.W, g.H);
      ctx.globalCompositeOperation = 'lighter';

      var sec = now / 1000, gf = C.clamp(g.glow / 100, 0, 1);
      heat = Math.max(0, heat - 0.045);
      var hVal = Math.min(1, gf + heat * 0.4);
      var c1 = C.parseHexRgb(g.c1), c2 = C.parseHexRgb(g.c2);
      var phase = (sec / Math.max(1.4, g.speedSec)) % 1, span = 0.09 + 0.06 * gf;

      for (var ci = 0; ci < 2; ci++) {
        var col = ci === 0 ? c1 : c2, headU = (phase + ci * 0.5) % 1;
        for (var si = 0; si < 12; si++) {
          var frac = si / 12, p0 = samplePerimeterPt(headU - frac * span, g), p1 = samplePerimeterPt(headU - ((si + 1) / 12) * span, g);
          ctx.strokeStyle = 'rgba(' + col[0] + ',' + col[1] + ',' + col[2] + ',' + ((1 - frac) * (1 - frac) * 0.52 * hVal).toFixed(3) + ')';
          ctx.lineWidth = Math.max(1.4, (g.T * 0.55 + 2.5) * (1 - 0.55 * frac));
          ctx.lineCap = 'round'; ctx.beginPath(); ctx.moveTo(p0[0], p0[1]); ctx.lineTo(p1[0], p1[1]); ctx.stroke();
        }
        var hPt = samplePerimeterPt(headU, g);
        ctx.fillStyle = 'rgba(' + col[0] + ',' + col[1] + ',' + col[2] + ',' + (0.65 * hVal).toFixed(3) + ')';
        ctx.beginPath(); ctx.arc(hPt[0], hPt[1], g.T * 0.48 + 3.2, 0, Math.PI * 2); ctx.fill();
        ctx.fillStyle = 'rgba(255,255,255,' + (0.90 * hVal).toFixed(3) + ')';
        ctx.beginPath(); ctx.arc(hPt[0], hPt[1], 2.0, 0, Math.PI * 2); ctx.fill();
      }
      if (g.liveDot && gf > 0) {
        var sT = (sec * 0.85) % 1;
        ctx.strokeStyle = 'rgba(255,255,255,' + ((1 - sT) * (1 - sT) * 0.55 * gf).toFixed(3) + ')';
        ctx.lineWidth = 1.4; ctx.beginPath(); ctx.arc(g.liveDot.x, g.liveDot.y, 3.2 + sT * 9.5, 0, Math.PI * 2); ctx.stroke();
      }
      if (g.bar && gf > 0) {
        var bx = g.bar.x0 + ((sec * 0.48) % 1) * g.bar.len;
        ctx.fillStyle = 'rgba(' + c1[0] + ',' + c1[1] + ',' + c1[2] + ',' + (0.55 * gf).toFixed(3) + ')';
        ctx.beginPath(); ctx.arc(bx, g.bar.y, 4.0, 0, Math.PI * 2); ctx.fill();
        ctx.fillStyle = 'rgba(255,255,255,' + (0.85 * gf).toFixed(3) + ')';
        ctx.beginPath(); ctx.arc(bx, g.bar.y, 1.8, 0, Math.PI * 2); ctx.fill();
      }
      ctx.globalCompositeOperation = 'source-over';
      rafId = requestAnimationFrame(tick);
    }

    return {
      setGeom: function (nextG) {
        geom = nextG;
        if (!rafId && ctx && geom && !document.hidden && (geom.glow > 0 || heat > 0.01)) rafId = requestAnimationFrame(tick);
      },
      pulse: function () {
        heat = 1.0;
        if (!rafId && ctx && geom && !document.hidden) rafId = requestAnimationFrame(tick);
      },
      resume: function () {
        if (!rafId && ctx && geom && !document.hidden && (geom.glow > 0 || heat > 0.01)) rafId = requestAnimationFrame(tick);
      }
    };
  }

  // ==================== 2. INPUT HUD (Unified OBS + Stage) ====================
  function renderInputHudSvg(cfg, opts) {
    var inp = DESIGN.input, KU = inp.keyUnit, KH = inp.keyHeight, KG = inp.keyGap;
    var rows = inp.layouts[cfg.layout] || inp.layouts['wasd-minimal'];
    var rad = (C.clamp(Number(cfg.slant) || 0, 0, 18) * Math.PI) / 180;
    var halfSkew = +(0.5 * KH * Math.tan(rad)).toFixed(2);
    var skewBleed = Math.ceil(halfSkew) + 2;
    var partMode = (opts && opts.part) || 'all';
    var kbdW = Math.max.apply(null, rows.map(function (row) {
      return row.reduce(function (a, c, i) { return a + (c.spacerW || c.w || KU) + (i > 0 ? KG : 0); }, 0);
    }));
    var kbdH = rows.length * KH + (rows.length - 1) * KG;
    var showKbd = partMode !== 'mouse';
    var showMouse = partMode === 'mouse' ? true : (partMode === 'kbd' ? false : (cfg.layout !== 'compact-keys' && !!cfg.showMouse));
    var ks = C.clamp((Number(cfg.keyboardScale ?? 100) || 100) / 100, 0.5, 2.0);
    var ms = C.clamp((Number(cfg.mouseScale ?? 100) || 100) / 100, 0.5, 2.0);
    var mouseH = rows.length <= 2 ? 98 : 118, mouseW = Math.round((mouseH / 162) * 112);
    var mouseGap = C.clamp(Number(cfg.mouseGap ?? 20), 0, 180);
    var kbdHalf = (kbdW / 2 + skewBleed) * ks, mouseHalf = (mouseW / 2) * ms;

    var padL, padR, padY, contentH, kbdCx, mouseCx, midY, vw, vh;
    if (showKbd && !showMouse) {
      padL = padR = padY = Math.ceil(14 * Math.max(1, ks)); contentH = kbdH * ks; kbdCx = padL + kbdHalf; midY = padY + contentH / 2; mouseCx = kbdCx; vw = Math.ceil(padL * 2 + kbdHalf * 2); vh = Math.ceil(padY * 2 + contentH);
    } else if (!showKbd && showMouse) {
      padL = padR = padY = Math.ceil(14 * Math.max(1, ms)); contentH = mouseH * ms; kbdCx = 0; mouseCx = padL + mouseHalf; midY = padY + contentH / 2; vw = Math.ceil(padL * 2 + mouseHalf * 2); vh = Math.ceil(padY * 2 + contentH);
    } else {
      padL = Math.ceil(24 * Math.max(1, ks)); padR = Math.ceil(24 * Math.max(1, showMouse ? ms : ks)); padY = Math.ceil(24 * Math.max(1, showMouse ? Math.max(ks, ms) : ks));
      contentH = Math.max(kbdH * ks, showMouse ? mouseH * ms : 0); kbdCx = padL + kbdHalf; midY = padY + contentH / 2;
      mouseCx = kbdCx + kbdHalf + mouseGap + mouseHalf;
      vw = Math.ceil(padL + kbdHalf * 2 + (showMouse ? mouseGap + mouseHalf * 2 : 0) + padR);
      vh = Math.ceil(padY * 2 + contentH);
    }

    var totalScale = C.clamp((Number(cfg.scale) || 100) / 100, 0.5, 2.0);
    var dispW = Math.round(vw * totalScale), dispH = Math.round(vh * totalScale);
    var gid = (opts && opts.gradPrefix) || 'hud';
    var gradColor = (opts && opts.effAccent) || cfg.accent || '#38bdf8';
    var pressTop = C.mixHex(cfg.pressBg || '#ffffff', '#ffffff', 0.14);
    var pressBot = C.mixHex(gradColor, '#ffffff', 0.26);
    var slantDeg = -Number(cfg.slant) || 0;
    var innerSkew = +(halfSkew * ((KH - 3) / KH)).toFixed(2);
    var activeSet = (opts && opts.activeSet) || new Set();
    var excitedUntil = (opts && opts.excitedUntil) || new Map();
    var nowMs = Date.now();
    var forceActiveOnAll = !!(opts && opts.allStatic);
    var centers = new Map();

    function keyCls(code) {
      var act = forceActiveOnAll && opts.forceActiveCode === code ? ' active' : (activeSet.has(code) ? ' active' : '');
      if (forceActiveOnAll) return act;
      var exc = activeSet.has(code) || (excitedUntil.get(code) || 0) > nowMs;
      return act + (exc ? ' is-excited' : ' is-idle hud-static');
    }

    var parts = [
      '<defs>',
      '<radialGradient id="' + gid + '-glow-grad" cx="50%" cy="50%" r="50%">',
      '<stop id="glow-stop-0" offset="0%" stop-color="' + gradColor + '" stop-opacity="0.95"/>',
      '<stop id="glow-stop-1" offset="38%" stop-color="' + gradColor + '" stop-opacity="0.52"/>',
      '<stop id="glow-stop-2" offset="72%" stop-color="' + gradColor + '" stop-opacity="0.18"/>',
      '<stop id="glow-stop-3" offset="100%" stop-color="' + gradColor + '" stop-opacity="0"/></radialGradient>',
      '<linearGradient id="' + gid + '-press-grad" x1="0%" y1="0%" x2="0%" y2="100%">',
      '<stop id="press-stop-0" offset="0%" stop-color="' + pressTop + '" stop-opacity="1"/>',
      '<stop id="press-stop-1" offset="100%" stop-color="' + pressBot + '" stop-opacity="0.9"/></linearGradient></defs>'
    ];

    if (showKbd) {
      var lCx = +(kbdW / 2).toFixed(2), lCy = +(kbdH / 2).toFixed(2);
      parts.push('<g id="kbd-group" transform="translate(' + kbdCx.toFixed(2) + ',' + midY.toFixed(2) + ') scale(' + ks.toFixed(4) + ') translate(' + (-lCx).toFixed(2) + ',' + (-lCy).toFixed(2) + ')">');
      rows.forEach(function (row, r) {
        var y = r * (KH + KG), x = 0;
        row.forEach(function (cell) {
          if (cell.spacerW) { x += cell.spacerW + KG; return; }
          var kw = cell.w || KU, d = chamferSkewPath(x, y, kw, KH, halfSkew, DESIGN.materials.keyChamferPx);
          var dIn = chamferSkewPath(x + 1.5, y + 1.5, kw - 3, KH - 3, innerSkew, DESIGN.materials.innerChamferPx);
          var cx = +(x + kw / 2).toFixed(2), cy = +(y + KH / 2).toFixed(2);
          var skewT = slantDeg ? (' transform="skewX(' + slantDeg + ')" style="transform-origin:' + cx + 'px ' + cy + 'px"') : '';
          centers.set(cell.code, { x: kbdCx + (cx - lCx) * ks, y: midY + (cy - lCy) * ks, w: kw * ks, h: KH * ks, skew: halfSkew * ks });
          var rx0 = +(x - halfSkew + 5).toFixed(2), rx1 = +(x + kw - halfSkew - 5).toFixed(2), ry = +(y + KH - 1.2).toFixed(2);
          var tx0 = +(x + halfSkew + 5.8).toFixed(2), ty0 = +(y + 2.5).toFixed(2);
          parts.push('<g class="v-key' + keyCls(cell.code) + '" data-code="' + C.escHtml(cell.code) + '">');
          parts.push('<ellipse class="v-bloom" cx="' + cx + '" cy="' + cy + '" rx="' + +(kw * 0.78 + 16).toFixed(1) + '" ry="' + +(KH * 0.88 + 16).toFixed(1) + '"' + skewT + '/>');
          parts.push('<path class="v-shadow" d="' + d + '" transform="translate(0, 3.2)"/>');
          parts.push('<path class="v-skirt" d="' + d + '" transform="translate(0, 2.5)"/>');
          parts.push('<g class="v-keycap-top"><path class="v-halo-far" d="' + d + '"/><path class="v-halo" d="' + d + '"/><path class="v-casing" d="' + d + '"/><path class="v-shape" d="' + d + '"/><path class="v-press-sheen" d="' + d + '"/><path class="v-inner-bevel" d="' + dIn + '"/>');
          parts.push('<line class="v-bottom-relief" x1="' + rx0 + '" y1="' + ry + '" x2="' + rx1 + '" y2="' + ry + '"/><line class="v-micro-tick" x1="' + tx0 + '" y1="' + ty0 + '" x2="' + +(tx0 + 3.4).toFixed(2) + '" y2="' + ty0 + '"/>');
          if (cell.isSpace) parts.push('<rect class="v-space-bar" x="' + +(cx - 20).toFixed(2) + '" y="' + +(cy - 1.1).toFixed(2) + '" width="40" height="2.2" rx="1.1"' + skewT + '/>');
          else parts.push('<text class="v-label" x="' + cx + '" y="' + cy + '" font-size="' + (cell.fs || 13.5) + '" text-anchor="middle" dominant-baseline="central"' + skewT + '>' + C.escHtml(cell.label) + '</text>');
          parts.push('</g></g>');
          x += kw + KG;
        });
      });
      parts.push('</g>');
    }

    var mouseCenterCanvas = { x: 0, y: 0, scale: 1 };
    if (showMouse) {
      var mp = inp.mousePaths, mScale = (mouseH / 162) * ms, moveDisp = cfg.showMove ? '' : 'display:none;';
      var regM = function (code, lx, ly, lw, lh) {
        centers.set(code, { x: mouseCx + (lx - 56) * mScale, y: midY + (ly - 80) * mScale, w: lw * mScale, h: lh * mScale, skew: 0 });
      };
      regM('MOUSE1', 35, 34, 34, 52); regM('MOUSE2', 77, 34, 34, 52); regM('MOUSE3', 56, 34, 12, 28);
      regM('MOUSE4', 13, 97, 8, 22); regM('MOUSE5', 13, 71, 8, 22);
      mouseCenterCanvas = { x: mouseCx * totalScale, y: (midY + 34 * mScale) * totalScale, scale: mScale * totalScale };

      parts.push('<g id="mouse-group" transform="translate(' + mouseCx.toFixed(2) + ',' + midY.toFixed(2) + ') scale(' + mScale.toFixed(4) + ') translate(-56,-80)">');
      var mBtns = [
        ['MOUSE5', 13, 71, 18, 24, mp.pM5, '0.9,1.8', null],
        ['MOUSE4', 13, 97, 18, 24, mp.pM4, '0.9,1.8', null],
        ['MOUSE1', 35, 34, 30, 38, mp.pM1, '1.2,2.4', mp.shoulderLeft],
        ['MOUSE2', 77, 34, 30, 38, mp.pM2, '1.2,2.4', mp.shoulderRight]
      ];
      mBtns.forEach(function (b) {
        var sl = b[7] ? ('<line class="m-shoulder" x1="' + b[7][0] + '" y1="' + b[7][1] + '" x2="' + b[7][2] + '" y2="' + b[7][3] + '"/>') : '';
        parts.push('<g class="m-item' + keyCls(b[0]) + '" data-code="' + b[0] + '"><ellipse class="v-bloom" cx="' + b[1] + '" cy="' + b[2] + '" rx="' + b[3] + '" ry="' + b[4] + '"/><path class="v-shadow" d="' + b[5] + '" transform="translate(' + b[6] + ')"/><path class="v-halo-far" d="' + b[5] + '"/><path class="v-halo" d="' + b[5] + '"/><path class="v-casing" d="' + b[5] + '"/><path class="v-shape" d="' + b[5] + '"/><path class="v-press-sheen" d="' + b[5] + '"/>' + sl + '</g>');
      });
      parts.push('<g class="m-item' + keyCls('MOUSE3') + '" data-code="MOUSE3"><ellipse class="v-bloom" cx="56" cy="34" rx="16" ry="26"/><rect x="50.4" y="18" width="11.2" height="32" rx="5.6" fill="rgba(3,6,14,0.85)" stroke="rgba(148,163,184,0.22)" stroke-width="0.9"/><rect class="v-halo-far" x="52" y="20" width="8" height="28" rx="4"/><rect class="v-halo" x="52" y="20" width="8" height="28" rx="4"/><rect class="v-casing" x="52" y="20" width="8" height="28" rx="4"/><rect class="v-shape" x="52" y="20" width="8" height="28" rx="4"/><rect class="v-press-sheen" x="52" y="20" width="8" height="28" rx="4"/><line class="m-seam" x1="53.6" y1="27.5" x2="58.4" y2="27.5"/><line class="m-seam" x1="53.6" y1="34" x2="58.4" y2="34"/><line class="m-seam" x1="53.6" y1="40.5" x2="58.4" y2="40.5"/></g>');
      parts.push('<polygon id="wheel-up-tri" class="wheel-dir" points="56,10.5 52.8,15.2 59.2,15.2"/><polygon id="wheel-down-tri" class="wheel-dir" points="56,57.5 52.8,52.8 59.2,52.8"/>');
      parts.push('<g class="m-item' + keyCls('MOUSE_BODY') + '" data-code="MOUSE_BODY"><ellipse class="v-bloom" cx="56" cy="114" rx="58" ry="66"/><path class="v-shadow" d="' + mp.pBody + '" transform="translate(1.5,3.2)"/><path class="v-halo-far" d="' + mp.pBody + '"/><path class="v-halo" d="' + mp.pBody + '"/><path class="v-casing" d="' + mp.pBody + '"/><path class="v-shape" d="' + mp.pBody + '"/><path class="m-seam" d="' + mp.pPalmSeam + '"/></g>');
      parts.push('<circle id="mouse-move-ring" cx="56" cy="114" r="14" style="' + moveDisp + '"/>');
      parts.push('<polygon points="56,109 61,114 56,119 51,114" fill="none" stroke="rgba(255,255,255,0.22)" stroke-width="0.9" style="' + moveDisp + '"/>');
      parts.push('<circle id="mouse-vector-dot" cx="56" cy="114" r="4"/></g>');
    }

    return {
      vw: vw, vh: vh, dispW: dispW, dispH: dispH, scaleFactor: totalScale,
      markup: parts.join(''), centers: centers, mouseCenterCanvas: mouseCenterCanvas
    };
  }

  function createInputFxController(canvasEl) {
    var ctx = canvasEl ? canvasEl.getContext('2d') : null;
    var particles = [], waves = [], trails = [], rafId = 0, lastT = 0;
    var accentHex = '#38bdf8', enabledGlow = 65;

    function tick(now) {
      rafId = 0;
      if (!ctx || !canvasEl) return;
      var dt = Math.min(0.05, Math.max(0.001, (now - lastT) / 1000));
      lastT = now;
      var dpr = Math.min(2, window.devicePixelRatio || 1);
      var cw = canvasEl.width / dpr, ch = canvasEl.height / dpr;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, cw, ch);
      ctx.globalCompositeOperation = 'lighter';

      for (var wi = waves.length - 1; wi >= 0; wi--) {
        var wv = waves[wi]; wv.age += dt;
        if (wv.age >= wv.life) { waves.splice(wi, 1); continue; }
        var wt = wv.age / wv.life, exp = 1 + 0.36 * (1 - (1 - wt) * (1 - wt));
        var ww = wv.w * exp, wh = wv.h * exp, hs = wv.skew * exp, x0 = wv.x - ww * 0.5, y0 = wv.y - wh * 0.5;
        ctx.strokeStyle = 'rgba(' + wv.r + ',' + wv.g + ',' + wv.b + ',' + ((1 - wt) * (1 - wt) * 0.56).toFixed(3) + ')';
        ctx.lineWidth = Math.max(0.8, 2.2 * (1 - 0.55 * wt));
        ctx.beginPath(); ctx.moveTo(x0 + hs + 4, y0); ctx.lineTo(x0 + ww + hs - 4, y0); ctx.lineTo(x0 + ww - hs - 4, y0 + wh); ctx.lineTo(x0 - hs + 4, y0 + wh); ctx.closePath(); ctx.stroke();
      }
      for (var pi = particles.length - 1; pi >= 0; pi--) {
        var p = particles[pi]; p.age += dt;
        if (p.age >= p.life) { particles.splice(pi, 1); continue; }
        p.x += p.vx * dt; p.y += p.vy * dt; p.vx *= 0.92; p.vy *= 0.92;
        var pt = p.age / p.life, pa = (1 - pt) * (1 - pt) * 0.88;
        ctx.strokeStyle = 'rgba(' + p.r + ',' + p.g + ',' + p.b + ',' + (pa * 0.85).toFixed(3) + ')';
        ctx.lineWidth = 2.0 * (1 - 0.45 * pt); ctx.lineCap = 'round';
        ctx.beginPath(); ctx.moveTo(p.x - p.vx * 0.032, p.y - p.vy * 0.032); ctx.lineTo(p.x, p.y); ctx.stroke();
        ctx.fillStyle = 'rgba(255,255,255,' + (pa * 0.95).toFixed(3) + ')';
        ctx.beginPath(); ctx.arc(p.x, p.y, 1.5 * (1 - 0.35 * pt), 0, Math.PI * 2); ctx.fill();
      }
      var rgbT = C.parseHexRgb(accentHex);
      for (var ti = trails.length - 1; ti >= 0; ti--) {
        var tp = trails[ti]; tp.age += dt;
        if (tp.age >= 0.28) { trails.splice(ti, 1); continue; }
        ctx.fillStyle = 'rgba(' + rgbT[0] + ',' + rgbT[1] + ',' + rgbT[2] + ',' + ((1 - tp.age / 0.28) * 0.55).toFixed(3) + ')';
        ctx.beginPath(); ctx.arc(tp.x, tp.y, 2.6 * (1 - tp.age / 0.28) + 1.0, 0, Math.PI * 2); ctx.fill();
      }
      ctx.globalCompositeOperation = 'source-over';
      if (waves.length || particles.length || trails.length) rafId = requestAnimationFrame(tick);
    }

    function kick() { if (!rafId && ctx) { lastT = performance.now(); rafId = requestAnimationFrame(tick); } }

    return {
      resize: function (w, h) {
        if (!canvasEl) return;
        var dpr = Math.min(2, window.devicePixelRatio || 1);
        var pw = Math.max(1, Math.round(w * dpr)), ph = Math.max(1, Math.round(h * dpr));
        if (canvasEl.width !== pw || canvasEl.height !== ph) { canvasEl.width = pw; canvasEl.height = ph; }
        canvasEl.style.width = w + 'px'; canvasEl.style.height = h + 'px';
      },
      setStyle: function (accent, glow) { accentHex = accent || '#38bdf8'; enabledGlow = Number(glow ?? 65); },
      spawnBurst: function (pos, scaleMul, isMouse) {
        if (!ctx || enabledGlow <= 0 || !pos) return;
        var rgb = C.parseHexRgb(accentHex), cx = pos.x * scaleMul, cy = pos.y * scaleMul, w = Math.max(24, pos.w * scaleMul), h = Math.max(24, pos.h * scaleMul);
        var n = isMouse ? 7 : 6;
        for (var i = 0; i < n; i++) {
          var ang = (Math.PI * 2 * i) / n + (Math.random() - 0.5) * 0.55, spd = 48 + Math.random() * 88;
          particles.push({ x: cx + (Math.random() - 0.5) * w * 0.25, y: cy + (Math.random() - 0.5) * h * 0.25, vx: Math.cos(ang) * spd, vy: Math.sin(ang) * spd - 12, age: 0, life: 0.28 + Math.random() * 0.16, r: rgb[0], g: rgb[1], b: rgb[2] });
        }
        if (particles.length > 96) particles.splice(0, particles.length - 96);
        waves.push({ x: cx, y: cy, w: w, h: h, skew: (pos.skew || 0) * scaleMul, age: 0, life: 0.34, r: rgb[0], g: rgb[1], b: rgb[2] });
        if (waves.length > 16) waves.splice(0, waves.length - 16);
        kick();
      },
      pushTrail: function (x, y) {
        if (!ctx || enabledGlow <= 0) return;
        trails.push({ x: x, y: y, age: 0 });
        if (trails.length > 22) trails.shift();
        kick();
      }
    };
  }

  // ==================== 3. GEAR CAROUSEL (Unified OBS + Stage) ====================
  function buildGearTickerLines(cfg, peakBpm) {
    var pages = Array.isArray(cfg.pages) && cfg.pages.length ? cfg.pages : ['sens'];
    var g = (cfg.games || []).find(function (x) { return x.id === cfg.activeGameId; }) || (cfg.games && cfg.games[0]) || { dpi: 800, sens: 0.3, crosshair: '' };
    var lines = [];
    if (pages.indexOf('sens') !== -1) {
      lines.push({ tag: 'DPI', text: g.dpi + ' × ' + Number(g.sens).toFixed(2), sub: 'eDPI ' + Math.round(g.dpi * g.sens) });
      if (g.crosshair) lines.push({ tag: '准星', text: g.crosshair, sub: '' });
    }
    if (pages.indexOf('gear') !== -1) {
      var p = cfg.peripherals || {};
      [['鼠标', p.mouse], ['键盘', p.keyboard], ['鼠标垫', p.mousepad], ['耳机', p.headset], ['显示器', p.monitor]].forEach(function (item) {
        if (item[1] && String(item[1]).trim()) lines.push({ tag: item[0], text: String(item[1]).trim(), sub: '' });
      });
    }
    if (pages.indexOf('stats') !== -1) {
      var st = cfg.stats || {};
      lines.push({ tag: '战绩', text: (st.wins || 0) + 'W - ' + (st.losses || 0) + 'L', sub: '' });
      if (peakBpm > 0) lines.push({ tag: '峰值', text: peakBpm + ' BPM', sub: '' });
    }
    if (!lines.length) lines.push({ tag: 'DPI', text: '800 × 0.30', sub: 'eDPI 240' });
    return lines;
  }

  function renderGearBodyHtml(cfg, state) {
    var mode = cfg.displayMode || 'ticker';
    var pageIdx = state.pageIdx || 0;
    if (mode !== 'card') {
      var lines = buildGearTickerLines(cfg, state.peakBpm || 0);
      var idx = pageIdx % lines.length;
      var ln = lines[idx];
      var flash = state.swapFlash ? '<span class="tk-swap-flash"></span>' : '';
      return {
        mode: mode, badge: '', dotsHtml: '',
        bodyHtml: '<div class="tk-row"><span class="tk-blade"><span class="tk-glint"></span></span><span class="tk-ember e1"></span><span class="tk-ember e2"></span><span class="tk-ember e3"></span><span class="tk-diamond"></span>' + flash + '<span class="tk-tag">' + C.escHtml(ln.tag) + '</span><span class="tk-slash">' + (mode === 'bare' ? '/' : '//') + '</span><span class="tk-val">' + C.escHtml(ln.text) + '</span>' + (ln.sub ? '<span class="tk-sub">' + C.escHtml(ln.sub) + '</span>' : '') + '</div>'
      };
    }
    var pages = Array.isArray(cfg.pages) && cfg.pages.length ? cfg.pages : ['sens'];
    var pidx = pageIdx % pages.length, cur = pages[pidx];
    var dotsHtml = pages.length > 1 ? pages.map(function (_, i) { return '<span class="gc-dot' + (i === pidx ? ' active' : '') + '"></span>'; }).join('') : '';
    var badge = 'AIM & SENSITIVITY', body = '';
    if (cur === 'sens') {
      var g = (cfg.games || []).find(function (x) { return x.id === cfg.activeGameId; }) || (cfg.games && cfg.games[0]) || { name: 'VALORANT', dpi: 800, sens: 0.3, yaw: 0.07 };
      var edpi = Math.round(g.dpi * g.sens * 10) / 10;
      var cm360 = (g.dpi > 0 && g.sens > 0 && g.yaw > 0) ? ((360 / (g.dpi * g.sens * g.yaw)) * 2.54).toFixed(1) + ' cm' : '--';
      var sStr = Number(g.sens).toFixed(2).replace(/\.?0+$/, '');
      if (sStr.indexOf('.') === -1 && Number(g.sens) < 1) sStr = Number(g.sens).toFixed(2);
      var np = []; if (g.scopeNote) np.push(g.scopeNote); if (g.crosshair) np.push('准星: ' + g.crosshair);
      body = '<div class="sens-hero"><span class="sens-game">' + C.escHtml(g.name) + '</span><span class="sens-pair">' + g.dpi + ' × ' + C.escHtml(sStr) + '</span></div>' +
        '<div class="sens-pills"><div class="sens-pill"><span>eDPI</span><b>' + edpi + '</b></div><div class="sens-pill"><span>360° 距离</span><b>' + cm360 + '</b></div></div>' +
        (np.length ? '<div class="sens-note">' + C.escHtml(np.join(' · ')) + '</div>' : '');
    } else if (cur === 'gear') {
      badge = 'PERIPHERALS // 外设';
      var p = cfg.peripherals || {};
      var rows = [['鼠标', p.mouse], ['键盘', p.keyboard], ['鼠标垫', p.mousepad], ['耳机', p.headset], ['显示器', p.monitor], ['其他', p.extra]].filter(function (x) { return x[1] && String(x[1]).trim(); });
      body = '<div class="gear-list">' + rows.map(function (r) { return '<div class="gear-row"><span class="k">' + C.escHtml(r[0]) + '</span><span class="v">' + C.escHtml(r[1]) + '</span></div>'; }).join('') + '</div>';
    } else {
      badge = 'SESSION // 今日状态';
      var st = cfg.stats || {};
      body = '<div class="stats-grid"><div class="stat-tile"><div class="lbl">今日战绩</div><div class="val">' + (st.wins || 0) + 'W - ' + (st.losses || 0) + 'L</div></div>' +
        '<div class="stat-tile"><div class="lbl">当前心率</div><div class="val">' + (state.liveStale || state.liveBpm <= 0 ? '--' : state.liveBpm + ' BPM') + '</div></div>' +
        '<div class="stat-tile"><div class="lbl">峰值心率</div><div class="val">' + (state.peakBpm > 0 ? state.peakBpm + ' BPM' : '--') + '</div></div>' +
        '<div class="stat-tile"><div class="lbl">峰值手速</div><div class="val">' + (state.peakKps || 0) + ' KPS</div></div></div>';
    }
    return { mode: 'card', badge: badge, dotsHtml: dotsHtml, bodyHtml: body };
  }

  // ==================== 4. PULSE CLOVE + ECG (Unified OBS + Stage) ====================
  function ecgAmplitude(phase) {
    var gauss = function (c, w, a) { var d = (phase - c) / w; return a * Math.exp(-d * d); };
    return clampEcg(gauss(0.16, 0.030, 0.14) + gauss(0.24, 0.011, -0.22) + gauss(0.27, 0.012, 1.00) + gauss(0.305, 0.013, -0.34) + gauss(0.47, 0.048, 0.30));
  }
  function clampEcg(v) { return C.clamp(v, -0.45, 1.05); }

  function drawEcgFrame(ctx, w, h, scale, ring, head, accentHex, fadeColor) {
    if (!ctx || w <= 0 || h <= 0) return;
    ctx.clearRect(0, 0, w, h);
    var rgb = C.parseHexRgb(accentHex), cStr = rgb[0] + ',' + rgb[1] + ',' + rgb[2];
    var rightX = w - 6 * scale, mid = h * 0.56, amp = h * 0.38, step = rightX / (ring.length - 1);

    ctx.strokeStyle = fadeColor ? fadeColor : ('rgba(' + cStr + ',0.22)');
    ctx.lineWidth = Math.max(1, scale * 0.9);
    ctx.setLineDash([3, 5]); ctx.beginPath(); ctx.moveTo(0, mid); ctx.lineTo(rightX, mid); ctx.stroke();
    ctx.setLineDash([]);

    ctx.beginPath();
    for (var i = 0; i < ring.length; i++) {
      var px = i * step, py = mid - ring[(head + i) % ring.length] * amp;
      if (i === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
    }

    var areaGrad = ctx.createLinearGradient(0, mid - amp, 0, mid);
    areaGrad.addColorStop(0, 'rgba(' + cStr + ',' + DESIGN.pulse.ecgAreaTopAlpha + ')');
    areaGrad.addColorStop(1, 'rgba(' + cStr + ',0)');
    ctx.save();
    ctx.lineTo(rightX, mid); ctx.lineTo(0, mid); ctx.closePath();
    ctx.globalCompositeOperation = 'lighter';
    ctx.fillStyle = areaGrad;
    ctx.fill();
    ctx.restore();

    ctx.beginPath();
    for (var j = 0; j < ring.length; j++) {
      var x2 = j * step, y2 = mid - ring[(head + j) % ring.length] * amp;
      if (j === 0) ctx.moveTo(x2, y2); else ctx.lineTo(x2, y2);
    }
    var strokeGrad = ctx.createLinearGradient(0, 0, rightX, 0);
    strokeGrad.addColorStop(0, 'rgba(' + cStr + ',0.04)');
    strokeGrad.addColorStop(0.55, 'rgba(' + cStr + ',0.70)');
    strokeGrad.addColorStop(0.88, 'rgba(' + cStr + ',1)');
    strokeGrad.addColorStop(1, '#ffffff');

    ctx.globalCompositeOperation = 'lighter';
    ctx.strokeStyle = strokeGrad;
    ctx.globalAlpha = 0.16; ctx.lineWidth = 10.5 * scale; ctx.stroke();
    ctx.globalAlpha = 0.36; ctx.lineWidth = 4.8 * scale; ctx.stroke();
    ctx.globalAlpha = 1; ctx.lineWidth = 2.3 * scale; ctx.stroke();

    var lastY = mid - ring[(head + ring.length - 1) % ring.length] * amp;
    ctx.fillStyle = 'rgba(' + cStr + ',0.16)'; ctx.beginPath(); ctx.arc(rightX, lastY, 9.5 * scale, 0, Math.PI * 2); ctx.fill();
    ctx.fillStyle = 'rgba(' + cStr + ',0.38)'; ctx.beginPath(); ctx.arc(rightX, lastY, 5.8 * scale, 0, Math.PI * 2); ctx.fill();
    ctx.strokeStyle = '#ffffff'; ctx.globalAlpha = 0.72; ctx.lineWidth = 1.3 * scale;
    ctx.beginPath(); ctx.moveTo(rightX - 10 * scale, lastY); ctx.lineTo(rightX + 10 * scale, lastY); ctx.moveTo(rightX, lastY - 6 * scale); ctx.lineTo(rightX, lastY + 6 * scale); ctx.stroke();
    ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
    var rd = 4.0 * scale;
    ctx.fillStyle = '#ffffff'; ctx.beginPath(); ctx.moveTo(rightX, lastY - rd); ctx.lineTo(rightX + rd, lastY); ctx.lineTo(rightX, lastY + rd); ctx.lineTo(rightX - rd, lastY); ctx.closePath(); ctx.fill();
  }

  function updateCloveOrbitalSvg(svgEl, sec, phase, tier, stale, accentHex) {
    if (!svgEl) return;
    var beatPulse = (!stale && phase >= 0) ? C.computeBeatPulse(phase) : 0;
    var auraScale = 0.96 + 0.08 * beatPulse + (tier === 'high' ? 0.05 : 0);
    var ring = svgEl.querySelector('#clove-aura-ring');
    var dia = svgEl.querySelector('#clove-aura-dia');
    var sh1 = svgEl.querySelector('#clove-shockwave');
    var sh2 = svgEl.querySelector('#clove-shockwave-dub');
    var bead = svgEl.querySelector('#clove-orbit-bead');
    var orbGroup = svgEl.querySelector('#clove-orbit-group');
    var tiers = DESIGN.hrTiers, tSpec = tiers[tier] || tiers.low;
    var tierOp = stale ? 0.24 : (tier === 'high' ? 0.62 : (tier === 'mid' ? 0.44 : 0.28));

    if (ring) {
      ring.setAttribute('transform', 'rotate(' + ((sec * tSpec.auraRotSpeed) % 360).toFixed(1) + ' 92 92)');
      ring.setAttribute('stroke-opacity', tierOp.toFixed(2));
    }
    if (dia) {
      dia.setAttribute('transform', 'rotate(' + (-(sec * tSpec.auraRotSpeed * 0.72) % 360).toFixed(1) + ' 92 92)');
      dia.setAttribute('stroke-opacity', (tierOp * 0.68).toFixed(2));
    }
    var setWave = function (el, startP, durP, baseR, spanR, maxA) {
      if (!el) return;
      if (stale || phase < startP || phase >= startP + durP) { el.setAttribute('stroke-opacity', '0'); return; }
      var wt = (phase - startP) / durP, e = 1 - (1 - wt) * (1 - wt);
      el.setAttribute('r', (baseR + spanR * e).toFixed(1));
      el.setAttribute('stroke-opacity', (maxA * (1 - wt) * (1 - wt)).toFixed(2));
    };
    setWave(sh1, 0.20, 0.54, 48, 38, 0.68);
    setWave(sh2, 0.38, 0.50, 44, 30, 0.44);
    if (orbGroup && bead) {
      orbGroup.setAttribute('transform', 'scale(' + auraScale.toFixed(3) + ')');
      var ang = sec * 2.2, rx = 86, ry = 30;
      bead.setAttribute('cx', (92 + Math.cos(ang) * rx).toFixed(1));
      bead.setAttribute('cy', (92 + Math.sin(ang) * ry).toFixed(1));
    }
    for (var mi = 0; mi < 6; mi++) {
      var mEl = svgEl.querySelector('#clove-mote-' + mi);
      if (!mEl) continue;
      var mp = sec * (stale ? 1.0 : tSpec.moteSpeed) * (mi % 2 === 0 ? 1 : -0.82) + mi * 1.0472;
      var mrx = (66 + 6 * (mi % 3)) * (1 + 0.06 * beatPulse), mry = (56 + 5 * ((mi + 1) % 3)) * (1 + 0.06 * beatPulse);
      mEl.setAttribute('cx', (92 + Math.cos(mp) * mrx).toFixed(1));
      mEl.setAttribute('cy', (92 + Math.sin(mp) * mry).toFixed(1));
      mEl.setAttribute('opacity', ((stale ? 0.35 : 0.78) * (0.55 + 0.45 * Math.sin(mp * 2))).toFixed(2));
    }
    var gStop = svgEl.querySelector('#clove-glow-stop');
    if (gStop && accentHex) gStop.setAttribute('stop-color', accentHex);
  }

  function buildCloveAuraSvgMarkup(accentHex) {
    var motes = '';
    for (var i = 0; i < 6; i++) {
      motes += '<circle id="clove-mote-' + i + '" cx="92" cy="92" r="2.2" fill="#ffffff" stroke="var(--accent, ' + accentHex + ')" stroke-width="1.2"/>';
    }
    return '<defs><radialGradient id="clove-glow-grad" cx="50%" cy="52%" r="48%">' +
      '<stop id="clove-glow-stop" offset="0%" stop-color="' + accentHex + '" stop-opacity="0.30"/>' +
      '<stop offset="72%" stop-color="' + accentHex + '" stop-opacity="0.06"/>' +
      '<stop offset="100%" stop-color="' + accentHex + '" stop-opacity="0"/></radialGradient></defs>' +
      '<circle id="clove-glow-disc" cx="92" cy="92" r="76" fill="url(#clove-glow-grad)"/>' +
      '<circle id="clove-shockwave" cx="92" cy="92" r="56" fill="none" stroke="var(--accent, ' + accentHex + ')" stroke-width="2" stroke-opacity="0"/>' +
      '<circle id="clove-shockwave-dub" cx="92" cy="92" r="48" fill="none" stroke="var(--accent, ' + accentHex + ')" stroke-width="1.6" stroke-opacity="0"/>' +
      '<circle id="clove-aura-ring" cx="92" cy="92" r="78" fill="none" stroke="var(--accent, ' + accentHex + ')" stroke-width="1.7" stroke-opacity="0.28" stroke-dasharray="10 6"/>' +
      '<polygon id="clove-aura-dia" points="92,14 170,92 92,170 14,92" fill="none" stroke="var(--accent, ' + accentHex + ')" stroke-width="1.2" stroke-opacity="0.20"/>' +
      '<g id="clove-orbit-group" style="transform-origin:92px 92px;"><g transform="rotate(' + DESIGN.pulse.cloveOrbitTiltDeg + ' 92 92)">' +
      '<ellipse cx="92" cy="92" rx="86" ry="30" fill="none" stroke="var(--accent, ' + accentHex + ')" stroke-opacity="0.45" stroke-width="1.2"/>' +
      '<circle id="clove-orbit-bead" cx="178" cy="92" r="2.6" fill="#ffffff" stroke="var(--accent, ' + accentHex + ')" stroke-width="1.6"/></g></g>' + motes;
  }

  root.SuiteWidgets = {
    chamferSkewPath: chamferSkewPath,
    effectiveCamColors: effectiveCamColors,
    renderCamFrameSvg: renderCamFrameSvg,
    createCamFxController: createCamFxController,
    renderInputHudSvg: renderInputHudSvg,
    createInputFxController: createInputFxController,
    buildGearTickerLines: buildGearTickerLines,
    renderGearBodyHtml: renderGearBodyHtml,
    ecgAmplitude: ecgAmplitude,
    drawEcgFrame: drawEcgFrame,
    buildCloveAuraSvgMarkup: buildCloveAuraSvgMarkup,
    updateCloveOrbitalSvg: updateCloveOrbitalSvg
  };
})(typeof window !== 'undefined' ? window : globalThis);
