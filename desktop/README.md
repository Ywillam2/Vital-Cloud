# vital-desktop · 照护端上位机（Qt Quick / QML）

毕设《面向慢性病患者的便携式多生理参数监测仪与云端预警平台》的**上位机**：一个 Qt 6 桌面窗口，轮询 `vital-cloud` 的 HTTP 接口，给照护者看患者状态、读数、趋势、预警，并能下发指令（立即采样 / 检测连接 / 改采样间隔）。

界面设计稿见 `../docs/design/上位机UI设计-v1.html`（同一套 token：`Theme.qml`）。

## 跑起来

前提：本机已开 `vital-cloud`（HTTP `:8080`）、MySQL、Mosquitto；有设备（ESP32 或 `vital-sim`）在上报数据。

1. **Qt Creator** 打开 `desktop/CMakeLists.txt`（不要开根目录那个，那个是后端）→ 选 Qt 6.10 MinGW 套件 → 构建运行。
2. 需要 **Qt Quick** 模块（Qt 安装器 Maintenance Tool 里 “Qt Quick” 勾上；只装了 qtbase 的话会找不到 `Qt6Quick`）。
3. 也可以命令行：

```bat
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:\Qt\6.10.3\mingw_64
cmake --build build
build\vital-desktop.exe
```

可选参数（默认就是本地）：

```bat
vital-desktop.exe --api http://127.0.0.1:8080 --device device001
```

## 文件

| 文件 | 作用 |
|---|---|
| `main.cpp` | 入口：解析 `--api` / `--device`，加载 QML 模块 `VitalDesktop` |
| `Main.qml` | 窗口骨架 + 数据（`XMLHttpRequest` 轮询 `/api/devices`、`/api/vital/latest`、`/api/alerts`、`/api/baseline`、`/api/cmds`、`/api/vital/history`）+ 预警 / 设备 / 控制三块 |
| `Theme.qml` | 设计 token（颜色、字体），对应设计稿的 `:root` |
| `AppBar.qml` | 顶栏：品牌 / 设备号 / 云端连接状态 |
| `HeroBand.qml` | 深松绿状态带：患者状态大字 + 设备事实 + 呼吸线（Canvas 动画，周期 = 60 / 呼吸率） |
| `VitalSlot.qml` | 一个读数位：大数字 + 个人阈值刻度带（下限 — 当前点 — 上限） |
| `TrendChart.qml` | 最近 10 分钟趋势：细格 + 阈值带（虚线）+ 折线 + 当前点（Canvas 自绘） |
| `Btn.qml` | 小按钮（primary / 普通 / quiet） |

## 当前状态（初稿）

- 只对 `device001` 一个设备；没有设备切换（顶栏胶囊是静态的）
- 2 秒轮询；没有做 WebSocket/MQTT 推送
- 状态色跟着 `/api/devices` 的 `health`（healthText → 健康/警告/危险）、`hwState`、`stale`、`online` 走；「警告/危险」时状态带变深琥珀 / 深绯
- 图表是 Canvas 自绘，未处理高 DPI 细节
- 没有做「演示态」切换（设计稿里的那 5 个状态是设计演示用的；真机看数据）
- **未做账号/设置类页面**（云端暂时没有账号体系）
