/* 全局配置 —— 修改云端地址只需要动这里（或在页面左下角点连接状态临时改，存在 localStorage） */
(function () {
  var VC = (window.VC = window.VC || {});

  function param(name) {
    try {
      var q = new URLSearchParams(window.location.search);
      return q.get(name);
    } catch (e) {
      return null;
    }
  }

  var fromQuery = param('api');
  if (fromQuery) {
    try { localStorage.setItem('vc.apiBase', fromQuery); } catch (e) {}
  }

  var saved = '';
  try { saved = localStorage.getItem('vc.apiBase') || ''; } catch (e) {}

  VC.config = {
    // 云端 vital-cloud 的 HTTP 地址（本机默认；上云后改成 http://服务器IP 或 https://域名）
    apiBase: (fromQuery || saved || 'http://127.0.0.1:8080').replace(/\/+$/, ''),
    refreshMs: 5000,          // 自动刷新间隔
    historyLimit: 2000,       // 趋势图原始记录最多取多少条
    alertsLimit: 200,         // 预警列表最多取多少条
    rejectsLimit: 60,         // 拒收列表最多取多少条
    trendRanges: [
      { key: '1h',  label: '1 小时', hours: 1,   source: 'history' },
      { key: '6h',  label: '6 小时', hours: 6,   source: 'history' },
      { key: '24h', label: '24 小时', hours: 24, source: 'hourly'  },
      { key: '7d',  label: '7 天',   hours: 168, source: 'hourly'  },
      { key: '30d', label: '30 天',  hours: 720, source: 'daily'   }
    ]
  };
})();
