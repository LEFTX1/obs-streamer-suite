(function (root) {
  'use strict';

  function clamp(v, min, max) {
    return Math.max(min, Math.min(max, v));
  }

  function escHtml(s) {
    return String(s || '')
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;');
  }

  function escXml(s) {
    return escHtml(s);
  }

  function parseHexRgb(hex) {
    var m = /^#?([0-9a-fA-F]{6})$/.exec(String(hex || '').trim());
    if (!m) return [56, 189, 248];
    var v = parseInt(m[1], 16);
    return [(v >> 16) & 255, (v >> 8) & 255, v & 255];
  }

  function toHexByte(n) {
    var h = clamp(Math.round(n), 0, 255).toString(16);
    return h.length < 2 ? '0' + h : h;
  }

  function mixHex(hexA, hexB, weightB) {
    var a = parseHexRgb(hexA);
    var b = parseHexRgb(hexB);
    var t = clamp(weightB, 0, 1);
    return '#' +
      toHexByte(a[0] * (1 - t) + b[0] * t) +
      toHexByte(a[1] * (1 - t) + b[1] * t) +
      toHexByte(a[2] * (1 - t) + b[2] * t);
  }

  function pickContrastText(hex) {
    var rgb = parseHexRgb(hex);
    var lum = (0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2]) / 255;
    return lum > 0.56 ? '#061220' : '#ffffff';
  }

  function computeHoldDeepenStyle(pressBg, accent, pressFg, pressStroke, holdMs) {
    var holdSec = Math.max(0, (Number(holdMs) || 0) / 1000 - 0.025);
    var depth = clamp(1 - Math.exp(-holdSec / 0.36), 0, 1);
    if (depth <= 0.002) {
      return { depth: 0, fill: pressBg, fg: pressFg, stroke: pressStroke, sheenOp: 0.38, labelStroke: 'none' };
    }
    var pRgb = parseHexRgb(pressBg);
    var aRgb = parseHexRgb(accent);
    var fRgb = parseHexRgb(pressFg);
    var calcLum = function (r, g, b) { return (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255; };
    var pressLum = calcLum(pRgb[0], pRgb[1], pRgb[2]);
    var pressIsNearWhite = pressLum > 0.78;
    var hs = pressIsNearWhite ? aRgb : pRgb;
    var hsMax = Math.max(hs[0], hs[1], hs[2]) / 255;
    var hsMin = Math.min(hs[0], hs[1], hs[2]) / 255;
    var hsAvg = (hs[0] + hs[1] + hs[2]) / (3 * 255);
    var deepHex;
    if ((hsMax - hsMin) < 0.14) {
      deepHex = '#121c30';
    } else {
      var deepCh = function (c255) {
        var vivid = clamp(hsAvg + (c255 / 255 - hsAvg) * 1.28, 0, 1);
        return Math.round(Math.pow(vivid, 2.0) * 0.34 * 255);
      };
      deepHex = '#' + toHexByte(deepCh(hs[0])) + toHexByte(deepCh(hs[1])) + toHexByte(deepCh(hs[2]));
    }
    var fill;
    if (pressIsNearWhite) {
      fill = depth <= 0.34 ? mixHex(pressBg, accent, depth / 0.34) : mixHex(accent, deepHex, (depth - 0.34) / 0.66);
    } else {
      fill = mixHex(pressBg, deepHex, depth);
    }
    var effRgb = parseHexRgb(fill);
    var fillLum = calcLum(effRgb[0], effRgb[1], effRgb[2]);
    var fgDark = calcLum(fRgb[0], fRgb[1], fRgb[2]) < 0.50;
    var lightBlend = fgDark ? clamp((0.52 - fillLum) / 0.22, 0, 1) : 0;
    var fg = lightBlend > 0.005 ? mixHex(pressFg, '#ffffff', lightBlend) : pressFg;
    var deepRim = mixHex(accent, '#ffffff', 0.34);
    var stroke = mixHex(pressStroke, deepRim, depth * 0.75);
    var sheenOp = +(0.38 * Math.max(0, 1 - 1.35 * depth)).toFixed(3);
    var labelStroke = lightBlend > 0.02 ? ('rgba(0,0,0,' + (0.78 * lightBlend).toFixed(2) + ')') : 'none';
    return { depth: depth, fill: fill, fg: fg, stroke: stroke, sheenOp: sheenOp, labelStroke: labelStroke };
  }

  function resolveHrTier(bpm, style, stale, fallbackCamC2) {
    var midBpm = (style && typeof style.midBpm === 'number') ? style.midBpm : 92;
    var highBpm = (style && typeof style.highBpm === 'number') ? style.highBpm : 105;
    var zoneColor = !style || style.zoneColor !== false;
    var customColor = (style && style.customColor) || '#ff3b6b';
    var tiers = (root.SUITE_DESIGN && root.SUITE_DESIGN.hrTiers) || {};
    var defLow = tiers.low || { accent: '#38bdf8', camC1: '#38bdf8', camC2: '#818cf8', barC1: '#38bdf8', barC2: '#38bdf8', barBorder: '#bae6fd', glowBonus: 8, camSpeedSec: 4.4, auraRotSpeed: 12, moteSpeed: 1, tierName: '冷静蓝' };
    if (stale || !bpm || bpm <= 0) {
      return Object.assign({ active: false, tier: 'low', bpm: 0, beatSec: 1.0 }, defLow);
    }
    var key = bpm >= highBpm ? 'high' : (bpm >= midBpm ? 'mid' : 'low');
    var base = tiers[key] || defLow;
    var clampedBpm = clamp(bpm, 40, 200);
    var out = Object.assign({ active: true, tier: key, bpm: bpm, beatSec: 60 / clampedBpm }, base);
    if (!zoneColor && /^#[0-9a-fA-F]{6}$/.test(customColor)) {
      out.accent = customColor;
      out.camC1 = customColor;
      out.camC2 = /^#[0-9a-fA-F]{6}$/.test(fallbackCamC2 || '') ? fallbackCamC2 : '#ff4d6d';
      out.barC1 = customColor;
      out.barC2 = customColor;
      out.barBorder = mixHex(customColor, '#ffffff', 0.65);
    }
    return out;
  }

  function computeBeatPulse(phase) {
    var lub = Math.exp(-Math.pow(phase - 0.24, 2) / 0.0025);
    var dub = 0.52 * Math.exp(-Math.pow(phase - 0.42, 2) / 0.0038);
    return clamp(lub + dub, 0, 1.25);
  }

  function showToast(el, msg, timerRef) {
    if (!el) return null;
    el.textContent = msg;
    el.classList.add('show');
    if (timerRef) clearTimeout(timerRef);
    return setTimeout(function () { el.classList.remove('show'); }, 2500);
  }

  function copyText(text, toastCb) {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).then(function () {
        if (toastCb) toastCb('已复制到剪贴板');
      }).catch(function () {
        if (toastCb) toastCb(text);
      });
    } else if (toastCb) {
      toastCb(text);
    }
  }

  function connectSuiteWs(wsPath, onMessage, opts) {
    if (location.protocol !== 'http:' && location.protocol !== 'https:') return { send: function () {}, getState: function () { return 0; } };
    var ws = null;
    var stopped = false;
    var retryMs = (opts && opts.retryMs) || 2500;
    function open() {
      if (stopped) return;
      try {
        var proto = location.protocol === 'https:' ? 'wss://' : 'ws://';
        ws = new WebSocket(proto + location.host + wsPath);
        ws.onopen = function () { if (opts && opts.onOpen) opts.onOpen(ws); };
        ws.onmessage = function (ev) {
          try { onMessage(JSON.parse(ev.data)); } catch (e) {}
        };
        ws.onclose = function () {
          ws = null;
          if (opts && opts.onClose) opts.onClose();
          if (!stopped) setTimeout(open, retryMs);
        };
        ws.onerror = function () { try { ws.close(); } catch (e) {} };
      } catch (e) {
        if (!stopped) setTimeout(open, retryMs);
      }
    }
    open();
    return {
      send: function (obj) {
        if (ws && ws.readyState === 1) {
          try { ws.send(typeof obj === 'string' ? obj : JSON.stringify(obj)); } catch (e) {}
          return true;
        }
        return false;
      },
      reconnect: function () {
        if (ws) try { ws.close(); } catch (e) {}
      },
      destroy: function () {
        stopped = true;
        if (ws) try { ws.close(); } catch (e) {}
      },
      readyState: function () { return ws ? ws.readyState : 0; }
    };
  }

  function applyCleanObsClass() {
    var params = new URLSearchParams(location.search);
    var isObs = /OBS\/|obs-project\.com/i.test(navigator.userAgent) || params.get('obs') === '1' || params.get('clean') === '1';
    if (isObs && params.get('panel') !== '1') {
      document.documentElement.classList.add('obs-clean');
      if (document.body) document.body.classList.add('obs-clean');
    }
    return isObs;
  }

  root.SuiteCore = {
    clamp: clamp,
    escHtml: escHtml,
    escXml: escXml,
    parseHexRgb: parseHexRgb,
    mixHex: mixHex,
    pickContrastText: pickContrastText,
    computeHoldDeepenStyle: computeHoldDeepenStyle,
    resolveHrTier: resolveHrTier,
    computeBeatPulse: computeBeatPulse,
    showToast: showToast,
    copyText: copyText,
    connectSuiteWs: connectSuiteWs,
    applyCleanObsClass: applyCleanObsClass
  };
})(typeof window !== 'undefined' ? window : globalThis);
