(function (root) {
  'use strict';

  function escHtml(s) {
    if (root.SuiteCore && root.SuiteCore.escHtml) return root.SuiteCore.escHtml(s);
    return String(s || '').replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  }

  var WIDGET_LABELS = {
    'input': '⌨ 键鼠映射',
    'pulse': '💓 心率',
    'cam-main': '📷 主摄边框',
    'cam-hand': '🖱 副摄边框',
    'gear': '⚙ 外设/灵敏度'
  };

  function injectStyles() {
    if (document.getElementById('obs-sync-styles')) return;
    var st = document.createElement('style');
    st.id = 'obs-sync-styles';
    st.textContent = [
      '#btn-obs-sync{display:inline-flex;align-items:center;gap:6px;height:30px;padding:0 11px;border-radius:7px;border:1px solid rgba(56,189,248,0.42);background:rgba(15,23,42,0.92);color:#e0f2fe;font-size:11.5px;font-weight:700;font-family:var(--font-ui,sans-serif);cursor:pointer;white-space:nowrap;transition:border-color 0.14s ease,background 0.14s ease;}',
      '#btn-obs-sync:hover{border-color:#38bdf8;background:rgba(14,165,233,0.22);color:#ffffff;}',
      '#btn-obs-sync.is-ok{border-color:rgba(52,211,153,0.62);background:rgba(6,78,59,0.55);color:#d1fae5;}',
      '#btn-obs-sync.is-warn{border-color:rgba(251,191,36,0.62);background:rgba(120,53,15,0.48);color:#fef3c7;}',
      '#obs-sync-modal{position:fixed;inset:0;background:rgba(4,7,14,0.78);display:none;align-items:center;justify-content:center;padding:18px;z-index:260;}',
      '#obs-sync-modal.open{display:flex;}',
      '.os-card{width:min(520px,100%);max-height:90vh;overflow-y:auto;border-radius:16px;background:#0b101c;border:1px solid rgba(56,189,248,0.34);box-shadow:0 24px 64px rgba(0,0,0,0.68);padding:18px;display:flex;flex-direction:column;gap:12px;color:#f8fafc;font-family:var(--font-ui,sans-serif);}',
      '.os-head{display:flex;align-items:center;justify-content:space-between;gap:10px;}',
      '.os-title{font-size:15px;font-weight:900;display:flex;align-items:center;gap:8px;}',
      '.os-close{height:28px;padding:0 10px;border-radius:7px;border:1px solid rgba(148,163,184,0.28);background:rgba(30,41,59,0.65);color:#cbd5e1;font-size:12px;font-weight:700;cursor:pointer;}',
      '.os-guide{font-size:11.5px;line-height:1.55;color:#bae6fd;background:rgba(14,165,233,0.10);border:1px solid rgba(56,189,248,0.24);border-radius:10px;padding:9px 11px;}',
      '.os-grid{display:grid;grid-template-columns:1fr 96px;gap:8px;}',
      '.os-field{display:flex;flex-direction:column;gap:4px;font-size:11.5px;color:#94a3b8;}',
      '.os-field input{width:100%;padding:7px 9px;border-radius:8px;border:1px solid rgba(148,163,184,0.24);background:rgba(6,9,14,0.92);color:#f8fafc;font-size:12px;font-family:var(--font-mono,monospace);}',
      '.os-toggle{display:flex;align-items:center;justify-content:space-between;font-size:12px;color:#cbd5e1;padding:2px 0;cursor:pointer;}',
      '.os-toggle input{accent-color:#38bdf8;width:15px;height:15px;cursor:pointer;}',
      '.os-actions{display:flex;flex-wrap:wrap;gap:7px;}',
      '.os-btn{height:32px;padding:0 12px;border-radius:8px;border:1px solid rgba(148,163,184,0.26);background:rgba(22,31,50,0.88);color:#e2e8f0;font-size:12px;font-weight:700;cursor:pointer;}',
      '.os-btn.primary{flex:1;min-width:165px;border-color:#38bdf8;background:linear-gradient(135deg,#0284c7,#2563eb);color:#ffffff;}',
      '.os-btn.danger{border-color:rgba(244,63,94,0.45);color:#fecdd3;background:rgba(136,19,55,0.28);}',
      '.os-btn:disabled{opacity:0.55;cursor:wait;}',
      '.os-status{font-size:12px;padding:8px 10px;border-radius:9px;border:1px solid rgba(148,163,184,0.20);background:rgba(15,23,42,0.75);color:#cbd5e1;word-break:break-word;}',
      '.os-status.ok{border-color:rgba(52,211,153,0.45);color:#a7f3d0;}',
      '.os-status.err{border-color:rgba(248,113,113,0.48);color:#fecaca;}',
      '.os-list{display:flex;flex-direction:column;gap:6px;max-height:190px;overflow-y:auto;}',
      '.os-src{display:flex;align-items:center;justify-content:space-between;gap:8px;padding:7px 10px;border-radius:8px;background:rgba(15,23,42,0.68);border:1px solid rgba(148,163,184,0.16);font-size:11.5px;}',
      '.os-src-dim{font-family:var(--font-mono,monospace);color:#7dd3fc;}'
    ].join('\n');
    document.head.appendChild(st);
  }

  function mount(containerOrSelector) {
    if (typeof document === 'undefined') return;
    if (document.body?.classList.contains('obs-clean') || document.documentElement.classList.contains('obs-clean')) return;
    var container = typeof containerOrSelector === 'string' ? document.querySelector(containerOrSelector) : containerOrSelector;
    if (!container || document.getElementById('btn-obs-sync')) return;

    injectStyles();

    var btn = document.createElement('button');
    btn.type = 'button';
    btn.id = 'btn-obs-sync';
    btn.textContent = '🔗 OBS红框同步';
    container.appendChild(btn);

    var modal = document.createElement('div');
    modal.id = 'obs-sync-modal';
    modal.innerHTML = [
      '<div class="os-card" role="dialog" aria-modal="true" aria-label="OBS WebSocket 红框自动同步">',
      '  <div class="os-head">',
      '    <div class="os-title">🔗 OBS 红框自动对齐 (WebSocket v5)</div>',
      '    <button type="button" class="os-close" id="os-btn-close">关闭</button>',
      '  </div>',
      '  <div class="os-guide">OBS 顶部菜单「工具 → WebSocket 服务器设置」勾选 <b>开启 WebSocket 服务器</b>（端口默认 4455）；勾选身份认证时请点「显示连接信息」复制密码填入下方，或取消勾选身份认证后直接点连接。</div>',
      '  <div class="os-grid">',
      '    <label class="os-field">OBS 地址<input type="text" id="os-host" value="127.0.0.1" /></label>',
      '    <label class="os-field">端口<input type="number" id="os-port" min="1" max="65535" value="4455" /></label>',
      '  </div>',
      '  <label class="os-field">WebSocket 密码<input type="password" id="os-password" autocomplete="off" placeholder="免密可留空；或填入 OBS 连接密码" /></label>',
      '  <label class="os-toggle"><span>调参数时自动同步 OBS 红框宽高</span><input type="checkbox" id="os-autosync" checked /></label>',
      '  <div class="os-actions">',
      '    <button type="button" class="os-btn primary" id="os-btn-connect">连接并对齐全部 OBS 红框</button>',
      '    <button type="button" class="os-btn" id="os-btn-sync">立即同步</button>',
      '    <button type="button" class="os-btn" id="os-btn-reset">重置裁剪/拉伸</button>',
      '    <button type="button" class="os-btn danger" id="os-btn-disc">断开</button>',
      '  </div>',
      '  <div class="os-status" id="os-status-box">正在读取连接状态...</div>',
      '  <div class="os-list" id="os-matched-list"></div>',
      '</div>'
    ].join('\n');
    document.body.appendChild(modal);

    var hostEl = modal.querySelector('#os-host');
    var portEl = modal.querySelector('#os-port');
    var pwdEl = modal.querySelector('#os-password');
    var autoEl = modal.querySelector('#os-autosync');
    var statusEl = modal.querySelector('#os-status-box');
    var listEl = modal.querySelector('#os-matched-list');
    var connectBtn = modal.querySelector('#os-btn-connect');
    var syncBtn = modal.querySelector('#os-btn-sync');
    var resetBtn = modal.querySelector('#os-btn-reset');
    var discBtn = modal.querySelector('#os-btn-disc');
    var hasSavedPwd = false;

    function setBusy(busy) {
      [connectBtn, syncBtn, resetBtn, discBtn].forEach(function (b) { b.disabled = !!busy; });
    }

    function applyStatus(st, actionMsg, actionOk) {
      if (!st) return;
      hasSavedPwd = !!st.hasPassword;
      if (document.activeElement !== hostEl && st.host) hostEl.value = st.host;
      if (document.activeElement !== portEl && st.port) portEl.value = String(st.port);
      autoEl.checked = st.autoSync !== false;
      pwdEl.placeholder = hasSavedPwd ? '已保存密码（留空保持不变，输入新密码可覆盖）' : '免密可留空；或填入 OBS 连接密码';

      var matched = Array.isArray(st.matchedSources) ? st.matchedSources : [];
      btn.classList.remove('is-ok', 'is-warn');
      if (st.connected) {
        btn.classList.add('is-ok');
        btn.textContent = '🟢 OBS已同步 (' + matched.length + '源)';
      } else if (st.lastError) {
        btn.classList.add('is-warn');
        btn.textContent = /密码|认证/.test(st.lastError) ? '🟡 OBS需密码' : '🟡 OBS未连接';
      } else {
        btn.textContent = '🔗 OBS红框同步';
      }

      statusEl.className = 'os-status' + (actionMsg ? (actionOk ? ' ok' : ' err') : (st.lastError ? ' err' : (st.connected ? ' ok' : '')));
      if (actionMsg) {
        statusEl.textContent = actionMsg;
      } else if (st.lastError) {
        statusEl.textContent = '⚠ ' + st.lastError;
      } else if (st.connected) {
        statusEl.textContent = '🟢 已连接 OBS' + (st.obsVersion ? ' ' + st.obsVersion : '') + ' · 匹配到 ' + matched.length + ' 个套件浏览器源';
      } else {
        statusEl.textContent = '未连接 OBS WebSocket（填写配置后点击上方绿色/蓝色按钮即可自动贴合红框）';
      }

      if (!matched.length) {
        listEl.innerHTML = st.connected ? '<div class="os-src"><span>当前 OBS 场景未发现指向本套件端口的浏览器源</span></div>' : '';
      } else {
        listEl.innerHTML = matched.map(function (m) {
          var lbl = WIDGET_LABELS[m.widget] || m.widget;
          return '<div class="os-src"><span><b>' + escHtml(m.inputName) + '</b> <span style="color:#94a3b8">(' + escHtml(lbl) + ')</span></span><span class="os-src-dim">' + m.currentW + '×' + m.currentH + ' ' + (m.synced ? '✓' : '→ ' + m.targetW + '×' + m.targetH) + '</span></div>';
        }).join('');
      }
    }

    function refreshStatus() {
      return fetch('/api/obs-sync/status').then(function (r) { return r.json(); }).then(function (st) {
        applyStatus(st);
        return st;
      }).catch(function () {});
    }

    btn.addEventListener('click', function () {
      modal.classList.add('open');
      refreshStatus();
    });
    modal.querySelector('#os-btn-close').addEventListener('click', function () { modal.classList.remove('open'); });
    modal.addEventListener('click', function (e) { if (e.target === modal) modal.classList.remove('open'); });

    connectBtn.addEventListener('click', function () {
      setBusy(true);
      var rawPwd = pwdEl.value;
      var payload = {
        enabled: true,
        host: hostEl.value.trim() || '127.0.0.1',
        port: Number(portEl.value) || 4455,
        autoSync: !!autoEl.checked,
        keepPassword: !rawPwd && hasSavedPwd
      };
      if (rawPwd) payload.password = rawPwd;
      fetch('/api/obs-sync/config', {
        method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(payload)
      }).then(function (r) { return r.json(); }).then(function (res) {
        if (res.ok) pwdEl.value = '';
        var cnt = res.sync && typeof res.sync.updatedCount === 'number' ? res.sync.updatedCount : 0;
        var msg = res.ok ? ('🟢 已连接并同步！本次更新了 ' + cnt + ' 个 OBS 浏览器源宽高') : ('❌ ' + (res.error || '连接失败'));
        applyStatus(res.status, msg, !!res.ok);
      }).catch(function (err) {
        statusEl.className = 'os-status err';
        statusEl.textContent = '请求失败: ' + err.message;
      }).finally(function () { setBusy(false); });
    });

    function runSyncAction(resetTransform) {
      setBusy(true);
      fetch('/api/obs-sync/sync', {
        method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ resetTransform: !!resetTransform })
      }).then(function (r) { return r.json(); }).then(function (res) {
        var msg = res.ok
          ? ('🟢 同步完成：调整尺寸 ' + (res.updatedCount || 0) + ' 个' + (resetTransform ? ('，重置裁剪/拉伸 ' + (res.resetCount || 0) + ' 项') : ''))
          : ('❌ ' + (res.error || '同步失败'));
        applyStatus(res.status, msg, !!res.ok);
      }).catch(function (err) {
        statusEl.className = 'os-status err';
        statusEl.textContent = '请求失败: ' + err.message;
      }).finally(function () { setBusy(false); });
    }

    syncBtn.addEventListener('click', function () { runSyncAction(false); });
    resetBtn.addEventListener('click', function () { runSyncAction(true); });
    discBtn.addEventListener('click', function () {
      setBusy(true);
      fetch('/api/obs-sync/config', {
        method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ enabled: false })
      }).then(function (r) { return r.json(); }).then(function (res) {
        applyStatus(res.status, '已断开 OBS WebSocket 连接', true);
      }).finally(function () { setBusy(false); });
    });

    refreshStatus();
  }

  root.SuiteObsSync = { mount: mount };
})(typeof window !== 'undefined' ? window : globalThis);
