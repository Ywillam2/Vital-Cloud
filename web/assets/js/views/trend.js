/* 趋势：指标切换 + 时间范围切换（原始记录 / 小时汇总 / 日级汇总）+ 个体阈值带 */
(function () {
  var VC = window.VC;
  var state = { metric: 'spo2', range: '24h' };

  function rangeOf(key) {
    var list = VC.config.trendRanges;
    for (var i = 0; i < list.length; i++) if (list[i].key === key) return list[i];
    return list[list.length - 1];
  }
  function sourceLabel(source) {
    if (source === 'history') return '原始记录';
    if (source === 'hourly') return '小时汇总均值';
    return '日级汇总均值';
  }
  function r1(v) { return Math.round(v * 10) / 10; }
  function fmtVal(metric, v) {
    if (v === null || v === undefined || !isFinite(v)) return '—';
    return VC.fmt.metricValue(metric, Number(v));
  }

  var view = {
    title: '趋势',

    mount: function (root) { this.root = root; return this.refresh(); },

    refresh: async function () {
      var root = this.root;
      if (!root) return;
      if (!(VC.state.devices || []).length) {
        root.innerHTML = VC.app.emptyState('还没有设备', '先让模拟器（或真机）上报一些数据，趋势图就有东西画了。');
        return;
      }
      var device = VC.state.currentDevice;
      var range = rangeOf(state.range);
      var now = Math.floor(Date.now() / 1000);
      var from = now - range.hours * 3600;

      try {
        var seriesPromise;
        if (range.source === 'history') seriesPromise = VC.api.history(device, from, now, VC.config.historyLimit);
        else if (range.source === 'hourly') seriesPromise = VC.api.hourly(device, range.hours);
        else seriesPromise = VC.api.daily(device, Math.max(1, Math.round(range.hours / 24)));

        var results = await Promise.all([
          seriesPromise,
          VC.api.baseline(device),
          VC.api.stats(device, range.hours),
          VC.api.alerts(device, 100)
        ]);
        this.data = {
          device: device, range: range, now: now, from: from,
          series: results[0].records || [],
          baselines: results[1].baselines || [],
          stats: results[2].stats || { count: 0 },
          alerts: (results[3].alerts || []).filter(function (a) { return a.ts >= from; })
        };
        this.render();
      } catch (e) {
        VC.app.renderError(root, e);
      }
    },

    render: function () {
      var root = this.root;
      var d = this.data;
      var m = VC.METRICS[state.metric];
      var range = d.range;

      // 组装当前指标的点
      var pts = [];
      if (range.source === 'history') {
        pts = d.series.filter(function (r) { return r[state.metric] !== null && r[state.metric] !== undefined; })
          .map(function (r) { return { x: r.ts, y: Number(r[state.metric]) }; });
      } else {
        var xKey = range.source === 'hourly' ? 'bucketTs' : 'dayTs';
        pts = d.series.filter(function (r) { return r.metric === state.metric && r.avg !== null; })
          .map(function (r) { return { x: r[xKey], y: Number(r.avg) }; });
      }

      var b = null;
      d.baselines.forEach(function (x) { if (x.metric === state.metric) b = x; });
      var band = (b && b.lowLimit != null && b.highLimit != null)
        ? { low: Number(b.lowLimit), high: Number(b.highLimit) } : null;

      var st = d.stats[state.metric] || { avg: null, min: null, max: null };

      var xFmt = function (ts) { return VC.fmt.clock(ts); };
      if (state.range === '7d') xFmt = VC.fmt.monthDay;
      if (state.range === '30d') xFmt = VC.fmt.monthDay;

      var metricTabs = VC.METRIC_ORDER.map(function (k) {
        var mm = VC.METRICS[k];
        return '<button type="button" data-metric="' + k + '" class="' + (k === state.metric ? 'is-active' : '') +
          '" style="--mc:' + mm.color + '">' + mm.name + '</button>';
      }).join('');

      var rangeTabs = VC.config.trendRanges.map(function (r) {
        return '<button type="button" data-range="' + r.key + '" class="' + (r.key === state.range ? 'is-active' : '') + '">' +
          r.label + '</button>';
      }).join('');

      var statCells = [
        ['平均', fmtVal(state.metric, st.avg), m.unit],
        ['最低', fmtVal(state.metric, st.min), m.unit],
        ['最高', fmtVal(state.metric, st.max), m.unit],
        ['记录数', d.stats.count == null ? '—' : String(d.stats.count), '条']
      ].map(function (c) {
        return '<div class="stat"><span class="stat-k">' + c[0] + '</span>' +
          '<span class="stat-v">' + c[1] + '<span class="stat-u">' + c[2] + '</span></span></div>';
      }).join('');

      // 四指标区间统计表
      var statRows = VC.METRIC_ORDER.map(function (k) {
        var mm = VC.METRICS[k];
        var s = d.stats[k] || {};
        return '<tr><td><span class="bt-name"><i class="mdot" style="background:' + mm.color + '"></i>' + mm.short + '</span></td>' +
          '<td class="num">' + fmtVal(k, s.avg) + '</td>' +
          '<td class="num">' + fmtVal(k, s.min) + '</td>' +
          '<td class="num">' + fmtVal(k, s.max) + '</td></tr>';
      }).join('');

      var alertHtml;
      if (d.alerts.length) {
        alertHtml = '<ul class="mini-alerts">' + d.alerts.slice(0, 8).map(function (a) {
          return '<li class="ma ma--l' + a.level + '"><span class="ma-dot"></span><div class="ma-body">' +
            '<p class="ma-msg">' + VC.fmt.esc(a.message || '') + '</p>' +
            '<p class="ma-meta">' + VC.fmt.dateTime(a.ts) + ' · ' + VC.fmt.levelText(a.level) + '</p></div></li>';
        }).join('') + '</ul>';
      } else {
        alertHtml = '<p class="quiet">这段时间内没有预警。</p>';
      }

      root.innerHTML = '' +
        '<div class="view view--trend">' +
          '<section class="card trend-bar">' +
            '<div class="seg" data-group="metric" role="tablist" aria-label="指标">' + metricTabs + '</div>' +
            '<div class="seg seg--range" data-group="range" role="tablist" aria-label="时间范围">' + rangeTabs + '</div>' +
          '</section>' +

          '<section class="card trend-card">' +
            '<div class="card-head">' +
              '<h2>' + m.name + ' · 最近 ' + range.label + '</h2>' +
              '<span class="card-note">' + sourceLabel(range.source) + ' · ' + pts.length + ' 个点' +
                (band ? ' · 阈值带 ' + r1(band.low).toFixed(1) + ' – ' + r1(band.high).toFixed(1) : '') + '</span>' +
            '</div>' +
            '<div class="trend-stats">' + statCells + '</div>' +
            '<div class="trend-chart" id="tr-chart"></div>' +
            '<div class="chart-cap">' +
              '<span><i class="swatch" style="background:' + m.color + '"></i>' + m.name + '</span>' +
              '<span><i class="swatch swatch--band" style="--mc:' + m.color + '"></i>个人阈值带</span>' +
              '<span class="cap-right">' + (b ? (b.personalized ? '个体化阈值' : '基线建立中 · 过渡阈值') : '尚无基线') + '</span>' +
            '</div>' +
          '</section>' +

          '<section class="grid-2">' +
            '<div class="card">' +
              '<div class="card-head"><h2>区间统计</h2><span class="card-note">' + VC.fmt.esc(d.device) + '</span></div>' +
              '<div class="table-wrap"><table class="btable">' +
                '<thead><tr><th>指标</th><th class="num">平均</th><th class="num">最低</th><th class="num">最高</th></tr></thead>' +
                '<tbody>' + statRows + '</tbody></table></div>' +
            '</div>' +
            '<div class="card">' +
              '<div class="card-head"><h2>区间内预警</h2><span class="card-note">' + d.alerts.length + ' 条</span></div>' +
              alertHtml +
            '</div>' +
          '</section>' +
        '</div>';

      // 事件绑定（每次 render 重新绑）
      var self = this;
      root.querySelectorAll('[data-group="metric"] button').forEach(function (btn) {
        btn.addEventListener('click', function () {
          state.metric = btn.getAttribute('data-metric');
          self.refresh();
        });
      });
      root.querySelectorAll('[data-group="range"] button').forEach(function (btn) {
        btn.addEventListener('click', function () {
          state.range = btn.getAttribute('data-range');
          self.refresh();
        });
      });

      VC.charts.lineChart(document.getElementById('tr-chart'), {
        points: pts,
        band: band,
        color: m.color,
        height: 360,
        unit: m.unit,
        fmt: function (val) { return VC.fmt.metricValue(state.metric, val); },
        xFormat: xFmt,
        emptyText: '这个时间范围内还没有「' + m.short + '」的数据'
      });
    },

    destroy: function () { this.root = null; }
  };

  VC.views = VC.views || {};
  VC.views.trend = view;
})();
