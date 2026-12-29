/* 总览：此刻状态 + 血氧趋势带 + 其余指标小卡 + 个体基线 + 最近预警 */
(function () {
  var VC = window.VC;

  function baselineOf(list, key) {
    for (var i = 0; i < list.length; i++) if (list[i].metric === key) return list[i];
    return null;
  }
  function num(v) { return (v === null || v === undefined || !isFinite(v)) ? null : Number(v); }
  function r1(v) { return Math.round(v * 10) / 10; }
  function r2(v) { return Math.round(v * 100) / 100; }
  function bandText(b) {
    if (!b || b.lowLimit == null || b.highLimit == null) return '—';
    return r1(b.lowLimit).toFixed(1) + ' – ' + r1(b.highLimit).toFixed(1);
  }
  function verdict(value, b) {
    if (value == null) return { tone: 'muted', text: '暂无读数' };
    if (!b) return { tone: 'muted', text: '尚无基线' };
    var s = VC.fmt.bandState(value, b.lowLimit, b.highLimit);
    if (s < 0) return { tone: 'danger', text: '低于个人阈值下限' };
    if (s > 0) return { tone: 'danger', text: '高于个人阈值上限' };
    return { tone: 'ok', text: '在个人阈值内' };
  }

  var view = {
    title: '总览',

    mount: function (root) { this.root = root; return this.refresh(); },

    refresh: async function () {
      var root = this.root;
      if (!root) return;
      var devices = VC.state.devices || [];
      if (!devices.length) {
        root.innerHTML = VC.app.emptyState('还没有设备', '启动 vital-sim 模拟一台设备，或等待真机第一包数据入库，这里就会亮起来。');
        return;
      }
      var device = VC.state.currentDevice;
      try {
        var now = Math.floor(Date.now() / 1000);
        var from = now - 40 * 60;
        var results = await Promise.all([
          VC.api.latest(device),
          VC.api.baseline(device),
          VC.api.alerts(device, 5),
          VC.api.history(device, from, now, 600)
        ]);
        this.latest = results[0];
        this.baselines = results[1].baselines || [];
        this.alerts = results[2].alerts || [];
        this.history = results[3].records || [];
        this.render();
      } catch (e) {
        VC.app.renderError(root, e);
      }
    },

    render: function () {
      var root = this.root;
      var device = VC.state.currentDevice;
      var latest = this.latest || {};
      var baselines = this.baselines || [];
      var spo2Base = baselineOf(baselines, 'spo2');
      var spo2Value = num(latest.spo2);
      var v = verdict(spo2Value, spo2Base);

      var note = '';
      if (spo2Base) {
        note = spo2Base.personalized
          ? '个体化阈值 · 样本 ' + spo2Base.sampleCount
          : (spo2Base.sampleCount > 0 ? '基线建立中 · 样本 ' + spo2Base.sampleCount : '尚无样本');
      }
      var meta = '';
      if (this.latest) {
        meta = '活动 ' + VC.fmt.esc(latest.activity || '—') +
          ' · 电量 ' + (latest.battery == null ? '—' : latest.battery + '%') +
          ' · 更新于 ' + VC.fmt.ago(latest.ts);
      }

      var tiles = ['hr', 'resp', 'temp'].map(function (key) {
        var m = VC.METRICS[key];
        var val = num(latest[key]);
        var b = baselineOf(baselines, key);
        var st = 'muted', flag = '—';
        if (val != null && b) {
          var s = VC.fmt.bandState(val, b.lowLimit, b.highLimit);
          st = s === 0 ? 'ok' : 'danger';
          flag = s === 0 ? '阈值内' : (s < 0 ? '低于下限' : '高于上限');
        }
        return '' +
          '<article class="tile" style="--mc:' + m.color + '">' +
            '<header class="tile-head"><span class="tile-name">' + m.name + '</span>' +
              '<span class="pill pill--' + st + ' pill--sm">' + flag + '</span></header>' +
            '<p class="tile-value"><b>' + (val == null ? '—' : VC.fmt.metricValue(key, val)) + '</b>' +
              '<span class="tile-unit">' + m.unit + '</span></p>' +
            '<div class="tile-spark" data-spark="' + key + '"></div>' +
            '<footer class="tile-foot"><span>阈值 ' + bandText(b) + '</span>' +
              '<span>基线 ' + (b && b.center != null ? r1(b.center).toFixed(1) : '—') + '</span></footer>' +
          '</article>';
      }).join('');

      var baseRows = VC.METRIC_ORDER.map(function (key) {
        var m = VC.METRICS[key];
        var b = baselineOf(baselines, key);
        var badge = '—';
        if (b) {
          if (b.personalized) badge = '<span class="tag tag--jade">个体化</span>';
          else if (b.sampleCount > 0) badge = '<span class="tag tag--amber">过渡中</span>';
          else badge = '<span class="tag">未建立</span>';
        }
        return '<tr>' +
          '<td><span class="bt-name"><i class="mdot" style="background:' + m.color + '"></i>' + m.short + '</span></td>' +
          '<td class="num">' + (b && b.center != null ? r1(b.center).toFixed(1) : '—') + '</td>' +
          '<td class="num">' + (b && b.spread != null ? r2(b.spread) : '—') + '</td>' +
          '<td class="num">' + bandText(b) + '</td>' +
          '<td class="num">' + (b ? b.sampleCount : '—') + '</td>' +
          '<td>' + badge + '</td>' +
          '</tr>';
      }).join('');

      var alertHtml = '';
      if (this.alerts.length) {
        alertHtml = '<ul class="mini-alerts">' + this.alerts.map(function (a) {
          return '<li class="ma ma--l' + a.level + '">' +
            '<span class="ma-dot"></span>' +
            '<div class="ma-body"><p class="ma-msg">' + VC.fmt.esc(a.message || '') + '</p>' +
            '<p class="ma-meta">' + VC.fmt.dateTime(a.ts) + ' · ' + VC.fmt.levelText(a.level) +
            (a.acknowledged ? ' · 已确认' : '') + '</p></div></li>';
        }).join('') + '</ul>';
      } else {
        alertHtml = '<p class="quiet">最近没有预警。</p>';
      }

      root.innerHTML = '' +
        '<div class="view view--overview">' +
          '<section class="hero card">' +
            '<div class="hero-copy">' +
              '<p class="kicker">此刻 · 血氧饱和度</p>' +
              '<p class="hero-value"><span class="hero-num">' + (spo2Value == null ? '—' : VC.fmt.metricValue('spo2', spo2Value)) + '</span>' +
                '<span class="hero-unit">%</span></p>' +
              '<p class="hero-verdict"><span class="pill pill--' + v.tone + '">' + v.text + '</span>' +
                (note ? '<span class="hero-note">' + VC.fmt.esc(note) + '</span>' : '') + '</p>' +
              '<dl class="hero-meta">' +
                '<div><dt>个人阈值</dt><dd>' + bandText(spo2Base) + '</dd></div>' +
                '<div><dt>基线</dt><dd>' + (spo2Base && spo2Base.center != null ? r1(spo2Base.center).toFixed(1) + ' %' : '—') + '</dd></div>' +
                '<div><dt>波动度</dt><dd>' + (spo2Base && spo2Base.spread != null ? r2(spo2Base.spread) : '—') + '</dd></div>' +
              '</dl>' +
              (meta ? '<p class="hero-sub">' + meta + '</p>' : '') +
            '</div>' +
            '<div class="hero-side">' +
              '<div class="hero-chart" id="ov-hero-chart"></div>' +
              '<div class="chart-cap">' +
                '<span><i class="swatch" style="background:' + VC.METRICS.spo2.color + '"></i>血氧</span>' +
                '<span><i class="swatch swatch--band" style="--mc:' + VC.METRICS.spo2.color + '"></i>个体阈值带</span>' +
                '<span class="cap-right">最近 40 分钟</span>' +
              '</div>' +
            '</div>' +
          '</section>' +

          '<section class="tiles">' + tiles + '</section>' +

          '<section class="grid-2">' +
            '<div class="card">' +
              '<div class="card-head"><h2>个体基线</h2>' +
                '<span class="card-note">' + VC.fmt.esc(device) + ' · 每 30 秒由定时分析刷新</span></div>' +
              '<div class="table-wrap"><table class="btable">' +
                '<thead><tr><th>指标</th><th class="num">基线中心</th><th class="num">波动度</th>' +
                '<th class="num">动态阈值</th><th class="num">样本</th><th>状态</th></tr></thead>' +
                '<tbody>' + baseRows + '</tbody></table></div>' +
            '</div>' +
            '<div class="card">' +
              '<div class="card-head"><h2>最近预警</h2>' +
                '<a class="card-link" href="#/alerts">全部预警</a></div>' +
              alertHtml +
            '</div>' +
          '</section>' +
        '</div>';

      // 画图
      var m = VC.METRICS.spo2;
      var spo2Pts = (this.history || []).filter(function (r) { return r.spo2 != null; })
        .map(function (r) { return { x: r.ts, y: Number(r.spo2) }; });
      var band = null;
      if (spo2Base && spo2Base.lowLimit != null && spo2Base.highLimit != null) {
        band = { low: Number(spo2Base.lowLimit), high: Number(spo2Base.highLimit) };
      }
      VC.charts.lineChart(document.getElementById('ov-hero-chart'), {
        points: spo2Pts,
        band: band,
        color: m.color,
        height: 236,
        unit: '%',
        fmt: function (val) { return String(Math.round(val)); },
        xFormat: function (ts) { return VC.fmt.clock(ts); },
        emptyText: '最近 40 分钟还没有血氧记录'
      });

      var self = this;
      ['hr', 'resp', 'temp'].forEach(function (key) {
        var host = root.querySelector('[data-spark="' + key + '"]');
        if (!host) return;
        var pts = (self.history || [])
          .filter(function (r) { return r[key] != null; })
          .map(function (r) { return { x: r.ts, y: Number(r[key]) }; });
        VC.charts.sparkline(host, { points: pts, color: VC.METRICS[key].color, height: 44 });
      });
    },

    destroy: function () { this.root = null; }
  };

  VC.views = VC.views || {};
  VC.views.overview = view;
})();
