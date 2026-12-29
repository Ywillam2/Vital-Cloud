/* 设备：设备列表 / 在线状态 / 改名 / 设为当前设备 / 导出 CSV */
(function () {
  var VC = window.VC;

  var view = {
    title: '设备',

    mount: function (root) { this.root = root; return this.refresh(); },

    refresh: async function () {
      var root = this.root;
      if (!root) return;
      try {
        var res = await VC.api.devices();
        var devices = res.devices || [];
        var latests = await Promise.all(devices.map(function (d) {
          return VC.api.latest(d.deviceId).catch(function () { return null; });
        }));
        this.devices = devices;
        this.latests = latests;
        VC.state.devices = devices;
        VC.app.renderDeviceSwitch();
        this.render();
      } catch (e) {
        VC.app.renderError(root, e);
      }
    },

    render: function () {
      var root = this.root;
      var devices = this.devices || [];
      var latests = this.latests || [];
      var self = this;

      if (!devices.length) {
        root.innerHTML = VC.app.emptyState('还没有设备', '设备第一次上报数据时会自动登记。启动 vital-sim 或接入真机后，这里就会多出一张卡片。');
        return;
      }

      var cards = devices.map(function (d, idx) {
        var latest = latests[idx];
        var cur = d.deviceId === VC.state.currentDevice;
        var name = VC.fmt.esc(d.displayName || d.deviceId);
        var latestHtml = latest
          ? VC.METRIC_ORDER.map(function (k) {
              var m = VC.METRICS[k];
              var v = latest[k];
              return '<span class="dv"><span class="dv-k">' + m.short + '</span>' +
                '<b>' + (v == null ? '—' : VC.fmt.metricValue(k, v)) + '</b>' +
                '<span class="dv-u">' + m.unit + '</span></span>';
            }).join('')
          : '<span class="quiet quiet--sm">还没有数据</span>';

        return '' +
          '<article class="card device-card' + (cur ? ' is-current' : '') + '">' +
            '<header class="device-head">' +
              '<span class="status-dot ' + (d.online ? 'is-on' : '') + '" title="' + (d.online ? '在线' : '离线') + '"></span>' +
              '<h2>' + name + '</h2>' +
              '<span class="device-id">' + VC.fmt.esc(d.deviceId) + '</span>' +
              (cur ? '<span class="tag tag--jade">当前设备</span>' : '') +
            '</header>' +
            '<dl class="device-meta">' +
              '<div><dt>在线状态</dt><dd>' + (d.online ? '在线' : '离线') + '</dd></div>' +
              '<div><dt>最近数据</dt><dd>' + (d.lastSeenAt ? VC.fmt.ago(d.lastSeenAt) : '—') + '</dd></div>' +
              '<div><dt>状态上报</dt><dd>' + (d.statusUpdatedAt ? VC.fmt.ago(d.statusUpdatedAt) : '未上报') + '</dd></div>' +
            '</dl>' +
            '<div class="device-latest">' + latestHtml + '</div>' +
            '<footer class="device-actions">' +
              (cur ? '' : '<button type="button" class="btn btn--use" data-device="' + VC.fmt.esc(d.deviceId) + '">设为当前设备</button>') +
              '<button type="button" class="btn btn--ghost btn-rename" data-device="' + VC.fmt.esc(d.deviceId) + '">改名</button>' +
              '<a class="btn btn--ghost" href="' + VC.fmt.esc(VC.api.exportUrl(d.deviceId)) + '" target="_blank" rel="noopener">导出 CSV</a>' +
            '</footer>' +
          '</article>';
      }).join('');

      root.innerHTML = '' +
        '<div class="view view--devices">' +
          '<p class="view-lead">设备第一次上报数据时会自动登记。可以给每台设备起个好记的名字，或者把其中一台设为“当前设备”。</p>' +
          '<section class="device-grid">' + cards + '</section>' +
        '</div>';

      root.querySelectorAll('.btn-use').forEach(function (btn) {
        btn.addEventListener('click', function () {
          VC.app.setDevice(btn.getAttribute('data-device'));
        });
      });
      root.querySelectorAll('.btn-rename').forEach(function (btn) {
        btn.addEventListener('click', async function () {
          var id = btn.getAttribute('data-device');
          var old = '';
          (self.devices || []).forEach(function (d) { if (d.deviceId === id) old = d.displayName || ''; });
          var name = window.prompt('给「' + id + '」起个备注名（不超过 64 字）', old);
          if (name === null) return;
          name = name.trim();
          if (!name) { VC.app.toast('备注名不能为空', 'danger'); return; }
          try {
            await VC.api.renameDevice(id, name);
            VC.app.toast('已改名为「' + name + '」');
            self.refresh();
          } catch (e) {
            VC.app.toast(e.message || '改名失败', 'danger');
          }
        });
      });
    },

    destroy: function () { this.root = null; }
  };

  VC.views = VC.views || {};
  VC.views.devices = view;
})();
