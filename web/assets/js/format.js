/* 指标元数据、格式化、文案 —— 新增指标只要往 METRICS / METRIC_ORDER 里加一项 */
(function () {
  var VC = (window.VC = window.VC || {});

  var METRICS = {
    spo2: { key: 'spo2', name: '血氧饱和度', short: '血氧', unit: '%', digits: 0, color: '#0E7A6C', ink: '#0B5E54' },
    hr:   { key: 'hr',   name: '心率',       short: '心率', unit: 'bpm', digits: 0, color: '#A9553F', ink: '#8C4433' },
    resp: { key: 'resp', name: '呼吸率',     short: '呼吸', unit: '次/分', digits: 0, color: '#3C6E99', ink: '#2F5A7E' },
    temp: { key: 'temp', name: '体温',       short: '体温', unit: '℃',   digits: 1, color: '#A8761A', ink: '#866012' }
  };

  // 首页 hero 固定看血氧；其余三个排在顶部小卡片里
  var METRIC_ORDER = ['spo2', 'hr', 'resp', 'temp'];

  var ALERT_NAMES = {
    spo2_low: '血氧偏低', spo2_high: '血氧偏高',
    hr_low: '心率偏慢', hr_high: '心率偏快',
    resp_low: '呼吸偏慢', resp_high: '呼吸偏快',
    temp_low: '体温偏低', temp_high: '体温偏高'
  };

  var LEVEL_TONE = { 1: 'info', 2: 'warn', 3: 'danger' };
  var LEVEL_TEXT = { 1: '提示', 2: '警告', 3: '严重' };

  function pad2(n) { return n < 10 ? '0' + n : '' + n; }

  function toDate(tsSec) { return new Date(tsSec * 1000); }

  // 12:04
  function clock(tsSec) {
    var d = toDate(tsSec);
    return pad2(d.getHours()) + ':' + pad2(d.getMinutes());
  }
  // 12:04:09
  function clockSec(tsSec) {
    var d = toDate(tsSec);
    return pad2(d.getHours()) + ':' + pad2(d.getMinutes()) + ':' + pad2(d.getSeconds());
  }
  // 12-25 18:15
  function dateTime(tsSec) {
    if (!tsSec) return '—';
    var d = toDate(tsSec);
    return pad2(d.getMonth() + 1) + '-' + pad2(d.getDate()) + ' ' + pad2(d.getHours()) + ':' + pad2(d.getMinutes());
  }
  // 12-25
  function monthDay(tsSec) {
    var d = toDate(tsSec);
    return pad2(d.getMonth() + 1) + '-' + pad2(d.getDate());
  }
  // 12-25 18:15:09
  function fullDateTime(tsSec) {
    if (!tsSec) return '—';
    var d = toDate(tsSec);
    return pad2(d.getMonth() + 1) + '-' + pad2(d.getDate()) + ' ' + pad2(d.getHours()) + ':' + pad2(d.getMinutes()) + ':' + pad2(d.getSeconds());
  }

  // “3 分钟前” / “刚刚”
  function ago(tsSec) {
    if (!tsSec) return '—';
    var s = Math.max(0, Math.floor(Date.now() / 1000) - tsSec);
    if (s < 10) return '刚刚';
    if (s < 60) return s + ' 秒前';
    if (s < 3600) return Math.floor(s / 60) + ' 分钟前';
    if (s < 86400) return Math.floor(s / 3600) + ' 小时前';
    return Math.floor(s / 86400) + ' 天前';
  }

  function fmtNum(v, digits) {
    if (v === null || v === undefined || !isFinite(v)) return '—';
    return Number(v).toFixed(digits === undefined ? 0 : digits);
  }

  // 按指标 key 格式化数值（不含单位）
  function metricValue(metricKey, v) {
    var m = METRICS[metricKey];
    return fmtNum(v, m ? m.digits : 1);
  }

  // 带单位
  function metricWithUnit(metricKey, v) {
    var m = METRICS[metricKey];
    if (!m) return fmtNum(v, 1);
    return fmtNum(v, m.digits) + (m.unit === '%' ? '%' : ' ' + m.unit);
  }

  function alertName(alert) {
    if (alert.alertType && ALERT_NAMES[alert.alertType]) return ALERT_NAMES[alert.alertType];
    return alert.alertType || '预警';
  }

  function levelText(level) { return LEVEL_TEXT[level] || '提示'; }
  function levelTone(level) { return LEVEL_TONE[level] || 'info'; }

  // 极简 HTML 转义（数据都来自自家后端，但养成习惯）
  function esc(s) {
    return String(s === undefined || s === null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;').replace(/'/g, '&#39;');
  }

  // 阈值状态：-1 低于下限，1 高于上限，0 在区间内
  function bandState(value, low, high) {
    if (low === null || low === undefined || high === null || high === undefined) return 0;
    if (value < low) return -1;
    if (value > high) return 1;
    return 0;
  }

  VC.METRICS = METRICS;
  VC.METRIC_ORDER = METRIC_ORDER;
  VC.fmt = {
    pad2: pad2, clock: clock, clockSec: clockSec, dateTime: dateTime, monthDay: monthDay,
    fullDateTime: fullDateTime, ago: ago, num: fmtNum, metricValue: metricValue,
    metricWithUnit: metricWithUnit, alertName: alertName, levelText: levelText,
    levelTone: levelTone, esc: esc, bandState: bandState
  };
})();
