# vital-cloud 照护端看板（web）

零依赖的静态网页：双击 `index.html` 就能用（`file://` 也能跑），直接调 `vital-cloud` 的 HTTP 接口（默认 `http://127.0.0.1:8080`）。

## 怎么打开

1. 先启动云端：`vital-cloud.exe`（MQTT/MySQL 照常）；再开一台或多台 `vital-sim.exe`。
2. 双击 `web/index.html`。
3. 如果云端地址不是 `127.0.0.1:8080`：
   - 点页面左下角的 **云端在线** 状态按钮，输入新地址（会记在 localStorage）；
   - 或者用查询参数：`index.html?api=http://服务器IP:8080`。

> 后端已经开了 CORS（`Access-Control-Allow-Origin: *`），所以 file:// 打开也能取数。
> 上云以后把地址改成云服务器地址即可；也可以把 web 目录丢给 Nginx 同源托管。

## 五个页面

| 页面 | 看什么 | 用到的接口 |
|---|---|---|
| 总览 | 此刻血氧大数字 + 40 分钟趋势带（个人阈值带叠加）、其余三项指标小卡、个体基线表、最近预警 | `vital/latest` `vital/history` `baseline` `alerts` |
| 趋势 | 指标（血氧/心率/呼吸/体温）× 时间范围（1h / 6h / 24h / 7d / 30d）切换；原始记录 / 小时汇总 / 日级汇总自动选择；区间统计与区间内预警 | `vital/history` `vital/hourly` `vital/daily` `vital/stats` `baseline` `alerts` |
| 预警 | 分级预警列表（提示/警告/严重），按设备/未确认筛选；点「确认」划线 | `alerts` `POST alerts/ack` |
| 数据质量 | 拒收原因分布条、最近被拒收的报文（原因 + 原文） | `rejects/stats` `rejects` |
| 设备 | 每台设备在线状态、最近数据、最新指标；改名；设为当前设备；导出 CSV | `devices` `device/rename` `export` |

页面每 5 秒自动刷新（标签页在后台时暂停）；连不上云端会显示错误卡片并自动重试。

## 目录结构

```
web/
├─ index.html                 页面骨架（rail 侧栏 + 顶栏 + #view-root）
├─ assets/
│  ├─ app.css                 全部样式；:root 里是设计 token（配色/字体/圆角/阴影）
│  └─ js/
│     ├─ config.js            全局配置：apiBase、刷新间隔、趋势时间范围表
│     ├─ format.js            指标元数据 METRICS、时间/数值格式化、阈值状态
│     ├─ api.js               所有 fetch 封装（换后端/加接口只改这里）
│     ├─ charts.js            自绘 SVG：折线图（带阈值带 + 悬浮提示）、迷你走势图
│     ├─ app.js               路由（hash）、设备切换、轮询、toast、错误态
│     └─ views/
│        ├─ overview.js       总览
│        ├─ trend.js          趋势
│        ├─ alerts.js         预警
│        ├─ quality.js        数据质量
│        └─ devices.js        设备
└─ README.md
```

技术选择：**原生 JS + CSS + SVG**，没有 CDN、没有构建步骤、没有 npm 依赖。
用的是普通 `<script>`（不是 ES module）——因为 ES module 在 `file://` 下会被浏览器按跨域拦掉，双击就打不开了。

## 怎么扩展

**加一个页面**：新建 `assets/js/views/foo.js`，写

```js
VC.views.foo = {
  title: '页面名',
  mount: function (root) { this.root = root; return this.refresh(); },
  refresh: async function () { /* 调 VC.api.xxx → this.render() */ },
  render: function () { this.root.innerHTML = '…'; },
  destroy: function () { this.root = null; }
};
```

然后在 `index.html` 里加 `<script src="assets/js/views/foo.js"></script>`，在 `app.js` 的 `VIEW_META` 里加标题，在 `index.html` 的 `<nav>` 里加一个 `<a href="#/foo" data-view="foo">`。

**加一个指标**：`format.js` 的 `METRICS` 加一项 + `METRIC_ORDER` 加 key；后端 `vital_record` / `baseline` 也要有同名字段。

**加一个接口**：在 `api.js` 里加一个函数（`get('/api/xxx', {…})` / `post(...)`），其他不动。

**改外观**：只动 `app.css` 顶部 `:root` 的变量（`--jade` 主色、`--bg` 底色、`--font-serif` 标题字体等）。

**新增页面要渲染图表**：`VC.charts.lineChart(hostEl, { points:[{x:ts,y:val}], band:{low,high}, color, unit, fmt, xFormat })`；迷你图 `VC.charts.sparkline(hostEl, { points, color })`。

**常用工具**：`VC.fmt`（时间、数值、转义）、`VC.state.currentDevice`（顶部选中的设备）、`VC.app.toast(msg)` / `VC.app.setDevice(id)` / `VC.app.refreshNow()`。
