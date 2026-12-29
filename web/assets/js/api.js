/* 云端 HTTP 接口封装 —— 所有 fetch 都从这里走，换后端/加接口只改这一个文件 */
(function () {
  var VC = window.VC;

  function ApiError(message, status) {
    this.name = 'ApiError';
    this.message = message;
    this.status = status || 0;
  }
  ApiError.prototype = Object.create(Error.prototype);
  ApiError.prototype.constructor = ApiError;

  function buildUrl(path, params) {
    var url = VC.config.apiBase + path;
    if (params) {
      var usp = new URLSearchParams();
      Object.keys(params).forEach(function (k) {
        var v = params[k];
        if (v !== undefined && v !== null && v !== '') usp.append(k, v);
      });
      var q = usp.toString();
      if (q) url += '?' + q;
    }
    return url;
  }

  async function request(method, path, params) {
    var url = buildUrl(path, params);
    var res;
    try {
      res = await fetch(url, { method: method, cache: 'no-store' });
    } catch (e) {
      throw new ApiError('无法连接到云端服务 ' + VC.config.apiBase, 0);
    }
    var body = null;
    try { body = await res.json(); } catch (e) { /* 非 JSON 响应 */ }
    if (!res.ok) {
      throw new ApiError((body && body.error) || ('HTTP ' + res.status), res.status);
    }
    return body;
  }

  function get(path, params) { return request('GET', path, params); }
  function post(path, params) { return request('POST', path, params); }

  VC.api = {
    ApiError: ApiError,
    buildUrl: buildUrl,

    health: function () { return get('/api/health'); },

    devices: function () { return get('/api/devices'); },

    // 最新一条记录；该设备还没有数据（404）时返回 null
    latest: async function (device) {
      try {
        var body = await get('/api/vital/latest', { device: device });
        return body.record || null;
      } catch (e) {
        if (e.status === 404) return null;
        throw e;
      }
    },

    history: function (device, from, to, limit) {
      return get('/api/vital/history', { device: device, from: from, to: to, limit: limit });
    },
    stats: function (device, hours) { return get('/api/vital/stats', { device: device, hours: hours }); },
    hourly: function (device, hours) { return get('/api/vital/hourly', { device: device, hours: hours }); },
    daily: function (device, days) { return get('/api/vital/daily', { device: device, days: days }); },

    baseline: function (device) { return get('/api/baseline', { device: device }); },

    alerts: function (device, limit) { return get('/api/alerts', { device: device, limit: limit }); },
    ackAlert: function (id) { return post('/api/alerts/ack', { id: id }); },

    rejects: function (device, limit) { return get('/api/rejects', { device: device, limit: limit }); },
    rejectStats: function (hours) { return get('/api/rejects/stats', { hours: hours }); },

    renameDevice: function (device, name) { return post('/api/device/rename', { device: device, name: name }); },

    exportUrl: function (device, from, to) {
      return buildUrl('/api/export', { device: device, from: from, to: to });
    }
  };
})();
