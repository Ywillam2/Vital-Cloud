/* 数据质量：拒收原因分布 + 最近被拒收的报文 */
(function () {
  var VC = window.VC;
  var state = { scope: 'all', hours: 24 };

  var HOURS_OPTS = [
    { h: 1, label: '近 1 小时' },
    { h: 24, label: '近 24 小时' },
    { h: 168, label: '近 7 天' }
  ];

  var view = {
    title: '数据质量',

    mount: function (root) { this.root = root; return this.refresh(); },

    refresh: async function () {
      var root = this.root;
      if (!root) return;
      var device = state.scope === 'device' ? VC.state.currentDevice : undefined;
      try {
        var results = await Promise.all([
          VC.api.rejectStats(state.hours),
          VC.api.rejects(device, VC.config.rejectsLimit)
        ]);
        this.stats = results[0];
        this.rejects = results[1].rejects || [];
        this.render();
      } catch (e) {
        VC.app.renderError(root, e);
      }
    },

    render: function () {
      var root = this.root;
      var st = this.stats || { total: 0, reasons: [] };
      var reasons = st.reasons || [];
      var list = this.rejects || [];

      var max = reasons.length ? Math.max.apply(null, reasons.map(function (r) { return r.count; })) : 1;
      var bars = reasons.length ? reasons.map(function (r) {
        var pct = Math.max(4, Math.round(r.count / max * 100));
        return '<div class="bar-row">' +
          '<span class="bar-label" title="' + VC.fmt.esc(r.reason) + '">' + VC.fmt.esc(r.reason) + '</span>' +
          '<span class="bar-track"><i style="width:' + pct + '%"></i></span>' +
          '<span class="bar-count">' + r.count + '</span>' +
          '</div>';
      }).join('') : '<p class="quiet">这段时间没有拒收记录。</p>';

      var rows = list.length ? list.map(function (r) {
        return '<tr>' +
          '<td class="nowrap">' + VC.fmt.dateTime(r.receivedAt) + '</td>' +
          '<td class="nowrap">' + VC.fmt.esc(r.deviceId || '—') + '</td>' +
          '<td>' + VC.fmt.esc(r.reason) + '</td>' +
          '<td class="mono cell-ellipsis" title="' + VC.fmt.esc(r.payload || '') + '">' + VC.fmt.esc(r.payload || '') + '</td>' +
          '</tr>';
      }).join('') : '<tr><td colspan="4" class="quiet">没有拒收记录。</td></tr>';

      root.innerHTML = '' +
        '<div class="view view--quality">' +
          '<section class="card quality-bar">' +
            '<div class="seg" data-group="scope">' +
              '<button type="button" data-scope="all" class="' + (state.scope === 'all' ? 'is-active' : '') + '">全部设备</button>' +
              '<button type="button" data-scope="device" class="' + (state.scope === 'device' ? 'is-active' : '') + '">当前设备</button>' +
            '</div>' +
            '<div class="seg" data-group="hours">' +
              HOURS_OPTS.map(function (o) {
                return '<button type="button" data-hours="' + o.h + '" class="' + (o.h === state.hours ? 'is-active' : '') + '">' + o.label + '</button>';
              }).join('') +
            '</div>' +
            '<div class="alerts-count"><span class="pill pill--info">拒收合计 ' + (st.total || 0) + '</span></div>' +
          '</section>' +

          '<section class="grid-2">' +
            '<div class="card">' +
              '<div class="card-head"><h2>拒收原因分布</h2><span class="card-note">清洗与校验阶段被挡下的报文</span></div>' +
              '<div class="bars">' + bars + '</div>' +
            '</div>' +
            '<div class="card quality-note">' +
              '<div class="card-head"><h2>这些记录为什么没有入库</h2></div>' +
              '<ul class="note-list">' +
                '<li><b>解析失败</b>：JSON 不合法、缺 ts、字段类型不对（例如 spo2 写成字符串）。</li>' +
                '<li><b>范围校验</b>：心率 20–250、血氧 50–100、呼吸 4–60、体温 30–43 之外的伪迹。</li>' +
                '<li><b>时钟异常</b>：ts 比服务器时间超前超过 1 天，或早于 2000 年（设备没对时）。</li>' +
              '</ul>' +
              '<p class="quiet quiet--sm">被拒收的原始报文不会消失，都留在 <code>vital_reject</code> 表里，方便回溯。</p>' +
            '</div>' +
          '</section>' +

          '<section class="card">' +
            '<div class="card-head"><h2>最近被拒收的报文</h2>' +
              '<span class="card-note">最多显示 ' + VC.config.rejectsLimit + ' 条</span></div>' +
            '<div class="table-wrap"><table class="btable btable--reject">' +
              '<thead><tr><th>时间</th><th>设备</th><th>拒收原因</th><th>原始报文</th></tr></thead>' +
              '<tbody>' + rows + '</tbody>' +
            '</table></div>' +
          '</section>' +
        '</div>';

      var self = this;
      root.querySelectorAll('[data-scope]').forEach(function (btn) {
        btn.addEventListener('click', function () { state.scope = btn.getAttribute('data-scope'); self.refresh(); });
      });
      root.querySelectorAll('[data-hours]').forEach(function (btn) {
        btn.addEventListener('click', function () { state.hours = Number(btn.getAttribute('data-hours')); self.refresh(); });
      });
    },

    destroy: function () { this.root = null; }
  };

  VC.views = VC.views || {};
  VC.views.quality = view;
})();
