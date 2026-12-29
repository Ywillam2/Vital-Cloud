/* 预警：分级列表 + 设备/状态筛选 + 确认（POST /api/alerts/ack） */
(function () {
  var VC = window.VC;
  var state = { scope: 'device', status: 'all' };

  var view = {
    title: '预警',

    mount: function (root) { this.root = root; return this.refresh(); },

    refresh: async function () {
      var root = this.root;
      if (!root) return;
      var device = VC.state.currentDevice;
      var scope = state.scope === 'device' ? device : undefined;
      try {
        var res = await VC.api.alerts(scope, VC.config.alertsLimit);
        this.all = res.alerts || [];
        this.render();
      } catch (e) {
        VC.app.renderError(root, e);
      }
    },

    render: function () {
      var root = this.root;
      var all = this.all || [];
      var list = state.status === 'unack'
        ? all.filter(function (a) { return !a.acknowledged; })
        : all;

      var counts = { 1: 0, 2: 0, 3: 0 };
      list.forEach(function (a) { counts[a.level] = (counts[a.level] || 0) + 1; });

      var chips = '<span class="pill pill--info">提示 ' + counts[1] + '</span>' +
        '<span class="pill pill--warn">警告 ' + counts[2] + '</span>' +
        '<span class="pill pill--danger">严重 ' + counts[3] + '</span>';

      var cards;
      if (!list.length) {
        cards = '<div class="card empty-card"><p class="quiet">' +
          (state.status === 'unack' ? '没有未确认的预警。' : '还没有预警记录。') +
          '</p><p class="quiet quiet--sm">预警由云端预警引擎写入：越过个体动态阈值并满足连续确认（v0.7 起为联合判定 Z / R / V + L-of-Q）才触发，并带冷却期。</p></div>';
      } else {
        cards = list.map(function (a) {
          var m = VC.METRICS[a.metric] || { unit: '' };
          var tag = a.personalized ? '个人动态阈值' : '通用参考阈值';
          var baseTxt = '';
          if (a.baselineCenter !== null && a.baselineCenter !== undefined) {
            baseTxt = ' · 基线 ' + VC.fmt.metricValue(a.metric, a.baselineCenter) +
              ' ± ' + (Math.round(a.baselineSpread * 100) / 100) + m.unit;
          }
          return '' +
            '<article class="alert-card alert-card--l' + a.level + (a.acknowledged ? ' is-ack' : '') + '">' +
              '<div class="alert-side">' +
                '<span class="alert-lv">' + VC.fmt.levelText(a.level) + '</span>' +
                '<span class="alert-type">' + VC.fmt.esc(VC.fmt.alertName(a)) + '</span>' +
              '</div>' +
              '<div class="alert-main">' +
                '<p class="alert-msg">' + VC.fmt.esc(a.message || '') + '</p>' +
                '<p class="alert-meta">' +
                  VC.fmt.dateTime(a.ts) + ' · ' + VC.fmt.esc(a.deviceId) + ' · 触发值 ' +
                  VC.fmt.metricWithUnit(a.metric, a.value) + ' · 阈值 ' +
                  VC.fmt.metricWithUnit(a.metric, a.threshold) + ' · 连续 ' + a.consecutiveCount +
                  ' 次 · ' + tag + baseTxt +
                  (a.triggerRule ? ' · 规则 ' + VC.fmt.esc(a.triggerRule) +
                    (a.riskScore !== null && a.riskScore !== undefined ? ' · R=' + a.riskScore : '') : '') +
                '</p>' +
              '</div>' +
              '<div class="alert-act">' +
                (a.acknowledged
                  ? '<span class="tag">已确认</span>'
                  : '<button type="button" class="btn btn--ack" data-id="' + a.id + '">确认</button>') +
              '</div>' +
            '</article>';
        }).join('');
      }

      root.innerHTML = '' +
        '<div class="view view--alerts">' +
          '<section class="card alerts-bar">' +
            '<div class="seg" data-group="scope">' +
              '<button type="button" data-scope="device" class="' + (state.scope === 'device' ? 'is-active' : '') + '">当前设备</button>' +
              '<button type="button" data-scope="all" class="' + (state.scope === 'all' ? 'is-active' : '') + '">全部设备</button>' +
            '</div>' +
            '<div class="seg" data-group="status">' +
              '<button type="button" data-status="all" class="' + (state.status === 'all' ? 'is-active' : '') + '">全部</button>' +
              '<button type="button" data-status="unack" class="' + (state.status === 'unack' ? 'is-active' : '') + '">未确认</button>' +
            '</div>' +
            '<div class="alerts-count">' + chips + '</div>' +
          '</section>' +
          '<section class="alerts-list">' + cards + '</section>' +
        '</div>';

      var self = this;
      root.querySelectorAll('[data-scope]').forEach(function (btn) {
        btn.addEventListener('click', function () {
          state.scope = btn.getAttribute('data-scope');
          self.refresh();
        });
      });
      root.querySelectorAll('[data-status]').forEach(function (btn) {
        btn.addEventListener('click', function () {
          state.status = btn.getAttribute('data-status');
          self.render();
        });
      });
      root.querySelectorAll('.btn--ack').forEach(function (btn) {
        btn.addEventListener('click', async function () {
          var id = btn.getAttribute('data-id');
          btn.disabled = true;
          try {
            await VC.api.ackAlert(id);
            VC.app.toast('已确认预警 #' + id);
            self.refresh();
          } catch (e) {
            btn.disabled = false;
            VC.app.toast(e.message || '确认失败', 'danger');
          }
        });
      });
    },

    destroy: function () { this.root = null; }
  };

  VC.views = VC.views || {};
  VC.views.alerts = view;
})();
