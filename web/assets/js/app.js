/* 应用壳：路由、设备切换、轮询刷新、提示条、错误态 */
(function () {
  var VC = window.VC;
  VC.views = VC.views || {};
  VC.state = { devices: [], currentDevice: null, online: false };

  var VIEW_META = {
    overview: { title: '总览', sub: '此刻状态、个体阈值与最近预警' },
    trend:    { title: '趋势', sub: '按指标与时间范围回看历史' },
    alerts:   { title: '预警', sub: '分级事件与确认' },
    quality:  { title: '数据质量', sub: '清洗、校验与被拒收的报文' },
    devices:  { title: '设备', sub: '在线状态与设备管理' }
  };

  var dom = {};
  var currentViewName = null;
  var ticking = false;
  var toastTimer = null;

  function $(id) { return document.getElementById(id); }

  function currentView() {
    return currentViewName ? VC.views[currentViewName] : null;
  }

  // ---------------- 提示条 / 空态 / 错误态 ----------------

  function toast(msg, tone) {
    var el = dom.toast;
    el.textContent = msg;
    el.className = 'toast' + (tone ? ' toast--' + tone : '');
    el.hidden = false;
    if (toastTimer) clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { el.hidden = true; }, 2600);
  }

  function emptyState(title, text) {
    return '<div class="view"><div class="card empty-card">' +
      '<h2>' + VC.fmt.esc(title) + '</h2>' +
      '<p class="quiet">' + VC.fmt.esc(text) + '</p>' +
      '</div></div>';
  }

  function renderError(root, err) {
    var msg = (err && err.message) ? err.message : '未知错误';
    root.innerHTML = '<div class="view"><div class="card error-card">' +
      '<h2>连接不到云端服务</h2>' +
      '<p>' + VC.fmt.esc(msg) + '</p>' +
      '<p class="quiet quiet--sm">请确认 vital-cloud.exe 正在运行（当前地址 ' + VC.fmt.esc(VC.config.apiBase) + '）。' +
      '页面每 5 秒会自动重试。</p>' +
      '<button type="button" class="btn btn--use" id="err-retry">立即重试</button>' +
      '</div></div>';
    var btn = $('err-retry');
    if (btn) btn.addEventListener('click', function () { refreshNow(); });
  }

  // ---------------- 顶部：设备切换 ----------------

  function deviceLabel(d) {
    return d.displayName || d.deviceId;
  }

  function renderDeviceSwitch() {
    var host = dom.deviceSwitch;
    if (!host) return;
    var devices = VC.state.devices || [];
    if (!devices.length) {
      host.innerHTML = '<span class="quiet quiet--sm">尚未发现设备</span>';
      return;
    }
    host.innerHTML = devices.map(function (d) {
      var active = d.deviceId === VC.state.currentDevice;
      return '<button type="button" class="chip' + (active ? ' is-active' : '') + '" data-device="' +
        VC.fmt.esc(d.deviceId) + '" aria-pressed="' + (active ? 'true' : 'false') + '">' +
        '<span class="dot' + (d.online ? ' is-on' : '') + '"></span>' +
        '<span class="chip-name">' + VC.fmt.esc(deviceLabel(d)) + '</span>' +
        '</button>';
    }).join('');
    host.querySelectorAll('.chip').forEach(function (btn) {
      btn.addEventListener('click', function () {
        setDevice(btn.getAttribute('data-device'));
      });
    });
  }

  function setDevice(id) {
    if (!id || id === VC.state.currentDevice) return;
    VC.state.currentDevice = id;
    try { localStorage.setItem('vc.device', id); } catch (e) {}
    renderDeviceSwitch();
    route();          // 重新挂载当前视图，让所有面板跟着换设备
  }

  // ---------------- 云端连接状态 ----------------

  function setApiState(online) {
    VC.state.online = online;
    if (!dom.apiDot) return;
    dom.apiDot.className = 'dot' + (online ? ' is-on' : '');
    dom.apiText.textContent = online ? '云端在线' : '云端离线';
    dom.apiPill.title = online
      ? '云端服务：' + VC.config.apiBase + '（点击修改地址）'
      : '连不上 ' + VC.config.apiBase + '（点击修改地址）';
  }

  async function refreshHeader() {
    try {
      await VC.api.health();
      setApiState(true);
    } catch (e) {
      setApiState(false);
    }
  }

  async function loadDevices() {
    try {
      var res = await VC.api.devices();
      var devices = res.devices || [];
      VC.state.devices = devices;
      // 当前设备失效时：先用上次记住的，再退到第一台
      var ids = devices.map(function (d) { return d.deviceId; });
      if (!VC.state.currentDevice || ids.indexOf(VC.state.currentDevice) === -1) {
        var saved = '';
        try { saved = localStorage.getItem('vc.device') || ''; } catch (e) {}
        VC.state.currentDevice = (saved && ids.indexOf(saved) !== -1) ? saved : (ids[0] || null);
      }
      renderDeviceSwitch();
      return true;
    } catch (e) {
      return false;
    }
  }

  // ---------------- 路由 ----------------

  function route() {
    var name = (location.hash || '').replace(/^#\/?/, '') || 'overview';
    if (!VC.views[name]) name = 'overview';
    if (name !== currentViewName) {
      var prev = currentView();
      if (prev && prev.destroy) prev.destroy();
      currentViewName = name;
    }
    var meta = VIEW_META[name] || { title: name, sub: '' };
    dom.viewTitle.textContent = meta.title;
    dom.viewSub.textContent = meta.sub;
    document.title = meta.title + ' · 呼吸监护';

    document.querySelectorAll('#nav a').forEach(function (a) {
      var on = a.getAttribute('data-view') === name;
      a.classList.toggle('is-active', on);
      if (on) a.setAttribute('aria-current', 'page'); else a.removeAttribute('aria-current');
    });

    var view = VC.views[name];
    dom.viewRoot.innerHTML = '';
    if (view && view.mount) view.mount(dom.viewRoot);
  }

  // ---------------- 轮询 ----------------

  async function refreshNow() {
    if (ticking) return;
    ticking = true;
    try {
      await refreshHeader();
      await loadDevices();
      var view = currentView();
      if (view && view.refresh) await view.refresh();
    } finally {
      ticking = false;
    }
  }

  function tick() {
    if (document.hidden) return;
    refreshNow();
  }

  // ---------------- 初始化 ----------------

  function init() {
    dom.viewTitle = $('view-title');
    dom.viewSub = $('view-sub');
    dom.viewRoot = $('view-root');
    dom.deviceSwitch = $('device-switch');
    dom.toast = $('toast');
    dom.apiPill = $('api-pill');
    dom.apiDot = $('api-dot');
    dom.apiText = $('api-text');

    dom.apiPill.addEventListener('click', function () {
      var next = window.prompt('云端服务地址（vital-cloud 的 HTTP 地址）', VC.config.apiBase);
      if (next === null) return;
      next = next.trim().replace(/\/+$/, '');
      if (!next) return;
      try { localStorage.setItem('vc.apiBase', next); } catch (e) {}
      location.reload();
    });

    window.addEventListener('hashchange', route);

    (async function boot() {
      await refreshHeader();
      await loadDevices();
      if (!location.hash) location.hash = '#/overview';
      route();
      setInterval(tick, VC.config.refreshMs);
    })();
  }

  VC.app = {
    toast: toast,
    emptyState: emptyState,
    renderError: renderError,
    renderDeviceSwitch: renderDeviceSwitch,
    setDevice: setDevice,
    refreshNow: refreshNow
  };

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', init);
  } else {
    init();
  }
})();
