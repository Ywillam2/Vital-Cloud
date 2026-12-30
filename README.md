# vital-cloud · 便携式多生理参数监测仪 云端服务平台

> 毕业设计《面向慢性病患者的便携式多生理参数监测仪与云端预警平台》——云端部分
> 当前进度：**v0.91 · 云端指令 + 硬件状态 + 看门狗（端侧接上）**——v0.7 联合判定 / v0.8 参数择优继续保留；v0.9 云端新增云端指令服务（`POST /api/cmd` → `cmd/{id}/req` → 设备 `cmd/{id}/ack` → 超时）、设备硬件状态主题（`vital/{id}/quality`）、数据超时看门狗（`/api/devices` 的 `stale`）和三档健康状态（`health`）；v0.91 固件接上指令回执 / quality 上报 / 手指按压检测（10 秒没按 → `finger_off` 暂停采样），采样默认 1 秒，`stale` 对 `finger_off` 豁免
>
> 先看这一页：**[docs/问题-决策-结果.md](docs/问题-决策-结果.md)** —— 每个问题怎么决策的、代码在哪、现在做到哪一步

## 1. 现在能做什么

```
┌──────────────┐  MQTT   ┌───────────┐  MQTT    ┌────────────────────────────────────────┐
│ vital-sim    │ ──────► │ Mosquitto │ ───────► │ vital-cloud（Qt6 控制台程序）            │
│ 模拟设备      │ vital/{id}/up  Broker │ vital/+/up │  ├─ 报文解析 + 范围校验                 │
└──────────────┘         └───────────┘          │  ├─ 入库 MySQL（去重 / 拒收留底）        │
        ▲                                        │  ├─ 定时分析：个体化基线（device_baseline）│
        │  alert/{id}/notify（预警通知）          │  ├─ 预警引擎：连续确认/分级/冷却 → alert_event│
        └────────────（AlertNotifier 发布）◄──────┤  └─ HTTP 接口 :8080                     │
                                                 └───────────────┬────────────────────────┘
                                                                 │ 浏览器 / curl / web 网页看板 (v0.6)
                                                                 ▼
                                  GET /api/health · /api/devices · /api/vital/latest|history|stats
                                  GET /api/baseline · /api/alerts · POST /api/alerts/ack
```

- `vital-sim`：不依赖板子的模拟设备，按固定间隔发心率 / 血氧 / 呼吸 / 体温（正常、渐恶化、带脏数据三种场景）
- `vital-cloud`：订阅 MQTT → 解析校验 → 写 MySQL；不合格的报文进 `vital_reject` 留底
- **个体化基线 + 预警引擎**（v0.2 起，v0.4 升级为 EWMA）：每 30 秒按近 `windowHours`（默认 360 小时 = 15 天，优先用小时汇总桶）的数据算一次「EWMA 中心 ± kSigma×波动度」的个人阈值（波动度 = 1.4826×MAD，冷启动期与人群先验加权混合），逐条判定并生成带解释的预警，写 `alert_event`，发布到 `alert/{deviceId}/notify`，详见 `docs/alert-engine.md`
- **照护端网页看板**（v0.6）：`web/index.html`，零依赖，五个页面：总览 / 趋势 / 预警 / 数据质量 / 设备
- **照护端上位机（`desktop/`，Qt Quick 初稿）**：QML 桌面窗口（设计稿 `docs/design/上位机UI设计-v1.html`）；2 秒轮询云端 HTTP：状态带（健康/警告/危险）、四个读数 + 个人阈值刻度带、10 分钟趋势、预警确认、设备/设备控制（立即采样 / 检测连接 / 改采样间隔）
- **v0.7 联合判定**（`alert.risk.enabled=true`）：静息门控 → 方向感知单侧 Z（SpO2 只看低侧，其余只看高侧）→ 多参数联合 R_k → 波动度失稳 V_k → L-of-Q 门控；`alert_event` 新增 `trigger_rule` / `risk_score` / `z_score` / `vol_ratio`，`/api/alerts` 与看板预警页同步显示
- **判定规则离线对照实验**（`tools/eval/`）：带真值标签的仿真队列（5 个种子 × 标准 / 亚临床两个场景），对比固定阈值 / 个体化基线 / 静息门控 / 方向感知单侧 Z / 波动度失稳 V_k / 多参数联合 R_k，结果见 `docs/experiment-report.md`（终版：方向感知单侧 Z 把误报 4.49 → 0.15 时段/人天、富集 64 倍；亚临床场景下 R_k 把检出 85.8% → 90.0%；择优参数已写回 config：kJoint 1.5、gammaV 1.2、gate 4/5）
- 17 个 HTTP 接口（14 个 GET 查询 + 3 个 POST 写操作）：以后的 Qt 桌面看板 / 网页 / Android 看板都调这一套，不用重新写后端
- **v0.9 云端指令 + 硬件状态 + 看门狗**：`POST /api/cmd` 下发指令（白名单 `set_interval` / `report_now` / `ping`）→ 发布 `cmd/{deviceId}/req` → 设备回 `cmd/{deviceId}/ack` → `device_command` 状态 `sent/acked/failed/timeout`（`command.timeoutSec` 默认 15 秒）；设备硬件状态走 `vital/{deviceId}/quality`（`ok` / `finger_off` / `sensor_fault`）；`/api/devices` 新增 `hwState`、`dataAgeSec`、`stale`（看门狗：30 秒没有效数据判失联）、`health` / `healthText`（健康 / 警告 / 危险）。报文见 `docs/protocol.md` §6–§8；`vital-sim` 也能回 ack（收到 `set_interval` / `report_now` / `ping` 会执行并回执）
- **v0.91 端侧接上**：固件订阅 `cmd/{id}/req`、解析 `cmdId/type/params/expireAt` → 执行 → 回 `cmd/{id}/ack`（`cmdId` 去重）；发 `vital/{id}/quality`（连续 10 秒没按压 → `finger_off` 并暂停采样，按回 → `ok` 恢复）；采样默认 1 秒（`set_interval` 范围 1~3600）；`stale` 对 `hwState=finger_off` 豁免。**固件待烧录验证**
- 板子到手后：固件按 `docs/protocol.md` 发同样的 JSON 即可，云端一行不用改

## 2. 目录结构

```
vital-cloud/
├─ CMakeLists.txt            顶层 CMake：一个工程编出两个 exe
├─ backend/                  ★ 云端服务 vital-cloud
│   ├─ config.example.json   配置模板
│   ├─ config.json           当前配置（改这个）
│   └─ src/
│       ├─ main.cpp             启动流程、命令行参数
│       ├─ appconfig.*          读取 config.json
│       ├─ vitalrecord.*        报文解析 + 范围校验
│       ├─ databasemanager.*    MySQL 读写（QMYSQL 优先，没有则自动 QODBC）
│       ├─ mqttservice.*        QMqttClient 连接、订阅、断线重连
│       ├─ ingestservice.*      入库流程：解析 → 校验 → 入库 / 拒收
│       ├─ baseline.h           个体化基线数据结构
│       ├─ baselineservice.*    定时分析：EWMA 中心 ± k×MAD → device_baseline
│       ├─ alertevent.*         预警事件结构 + 指标中文名/单位
│       ├─ alertengine.*        预警引擎：持续确认、分级、冷却、解释文案
│       ├─ alertnotifier.*      通知调度：发布 alert/{deviceId}/notify
│       ├─ maintenanceservice.* 数据维护：定期清理过期原始记录 / 拒收留底（v0.3）
│       ├─ commandservice.*     云端指令：POST /api/cmd → cmd/{id}/req → 等 ack / 超时（v0.9）
│       ├─ watchdogservice.*    数据超时看门狗：30 秒没有效数据判失联（v0.9）
│       └─ httpserver.*         轻量 HTTP 接口（建在 QTcpServer 上，支持 POST）
├─ simulator/                ★ 模拟设备 vital-sim
│   └─ src/main.cpp
├─ sql/
│   ├─ schema.sql            建库建表（可重复执行）
│   ├─ upgrade_v0.2.sql      v0.1 → v0.2 升级脚本（建 device_baseline、重建 alert_event）
│   ├─ upgrade_v0.3.sql      v0.2 → v0.3 升级脚本（建 vital_hourly 并从已有数据回填）
│   ├─ upgrade_v0.4.sql      v0.3 → v0.4 升级脚本（建 vital_daily 并按本地日期回填）
│   ├─ upgrade_v0.5.sql      v0.4 → v0.5 升级脚本（device 表加 online / status_updated_at）
│   ├─ upgrade_v0.7.sql      v0.6 → v0.7 升级脚本（device_baseline 加 vol_*；alert_event 加 trigger_rule / risk_score / z_score / vol_ratio）
│   ├─ upgrade_v0.9.sql      v0.8 → v0.9 升级脚本（建 device_command 表；device 表加 hw_state / hw_state_ts / hw_state_at）
│   └─ create_user.sql       建专用数据库账号 vital
├─ broker/
│   ├─ mosquitto.auth.conf   Mosquitto 开启账号鉴权的配置
│   └─ aclfile               主题权限表
├─ firmware/                ★ 设备端固件（ESP32-S3 · Arduino 工程，见 firmware/esp32s3_vital/README.md）
│   └─ esp32s3_vital/           WiFi 接入 + SNTP 对时 + 本地清洗 + 断网缓存补发 + MQTT 上报(QoS1) + LWT 在线状态
├─ web/                      ★ 照护端网页看板（零依赖，双击 web/index.html 打开；见 web/README.md）
├─ desktop/                  ★ 照护端上位机（Qt Quick / QML 桌面客户端初稿；见 desktop/README.md）
├─ tools/eval/               ★ 判定规则离线对照实验（Python + numpy，带真值标签的仿真队列；cpp_replay/ 用真实 C++ 引擎回放同一队列；见 tools/eval/README.md）
└─ docs/
    ├─ protocol.md           MQTT 主题 / 报文格式 / 校验规则 / 表结构 / 预警下发报文
    ├─ 问题-决策-结果.md      一页速览：要解决什么问题 → 怎么决策 → 代码在哪 → 做到哪一步
    ├─ experiment-report.md  判定规则离线对比实验报告（假设 / 口径 / 主对照表 / 参数扫描 / 局限）
    ├─ alert-engine.md       个体化基线算法、预警规则、配置项、验收步骤
    ├─ data-volume.md        数据量估算、小时汇总、15 天窗口、过期清理
    └─ deploy-cloud.md       以后搬云服务器要改什么
```

## 3. 环境要求

| 东西 | 要求 | 说明 |
|---|---|---|
| Qt | 6.9+（你是 6.10），**带 Qt MQTT 附加模块**，MinGW 64-bit 套件 | 没有 MSVC 没关系，MinGW 就行 |
| MySQL | 8.x，服务在运行 | 已装 |
| MySQL Connector/ODBC | 64 位 | **见下方说明**，大概率已经随 MySQL Installer 装了 |
| Mosquitto | 2.x | 已有：`E:\Program Files\Mosquitto` |

> **关于数据库驱动（重要）**：Qt 官方 Windows 安装包**不带** QMYSQL 插件（只带 SQLite、ODBC、PostgreSQL）。
> 所以本项目的数据库层做成了两条路：`mysql.driver` 为 `auto`（默认）时，有 QMYSQL 就用 QMYSQL，没有就自动走
> **QODBC**（Qt 自带）＋ **MySQL Connector/ODBC**（MySQL 的 ODBC 驱动）。你只需要确认下面第 3 步那一个驱动在，就不用自己编译插件。

## 4. 六步跑通

以下命令的“项目根目录”指 `vital-cloud` 这个文件夹。

### 第 1 步：启动 Mosquitto（先用匿名配置）

用你之前已经改好的 `E:\Program Files\Mosquitto\mosquitto.conf`（里面有 `listener 1883 0.0.0.0` 和 `allow_anonymous true`）。在该目录打开 cmd：

```
mosquitto.exe -c mosquitto.conf -v
```

窗口不要关。看到 `Opening ipv4 listen socket on port 1883.` 和 `mosquitto version 2.1.4 running` 就对了。

### 第 2 步：建库、建表、建账号

在项目根目录打开 cmd：

```
mysql -u root -p < sql\schema.sql
mysql -u root -p < sql\create_user.sql
```

两条都会提示输入 root 密码。第二条会建好账号 `vital` / 密码 `Vital@2026`（想改密码就改 `sql\create_user.sql` 和 `backend\config.json` 两处）。

- 提示 `'mysql' 不是内部或外部命令` → 用完整路径：`"C:\Program Files\MySQL\MySQL Server 8.0\bin\mysql.exe" -u root -p < sql\schema.sql`
- 或者打开开始菜单的 **MySQL 8.0 Command Line Client**，输入 root 密码后执行 `source E:/你的路径/vital-cloud/sql/schema.sql`（`source` 后面的路径用正斜杠）

> **从旧版本升级上来的数据库（你属于这种）**：多跑五条升级脚本：
> ```
> mysql -u root -p < sql\upgrade_v0.2.sql
> mysql -u root -p < sql\upgrade_v0.3.sql
> mysql -u root -p < sql\upgrade_v0.4.sql
> mysql -u root -p < sql\upgrade_v0.5.sql
> mysql -u root -p < sql\upgrade_v0.7.sql
> ```
> v0.2 会新建 `device_baseline` 表并把 v0.1 那张一直为空的 `alert_event` 按新结构重建；
> v0.3 会新建 `vital_hourly` 小时汇总表并把已有 `vital_record` 按整点回填；v0.4 新建 `vital_daily` 日级汇总表并按本地日期回填；
> v0.5 给 `device` 表加 `online`、`status_updated_at` 两列（设备在线状态）；v0.7 给 `device_baseline` 加 `vol_short/vol_long/vol_ratio`、给 `alert_event` 加 `trigger_rule/risk_score/z_score/vol_ratio`（联合判定）。
> 已有的 `vital_record` 原始数据都不动。不跑的话，`vital-cloud` 启动时会报“缺少数据表”或“Unknown column”。脚本都可重复执行。

### 第 3 步：确认 MySQL Connector/ODBC 在不在

在 PowerShell 里执行：

```powershell
Get-OdbcDriver -Name "*MySQL*" | Select-Object Name, Platform
```

能看到一行 `MySQL ODBC 8.0 Unicode Driver`（或 8.1/9.x）就通过。

没有输出的话，两种办法装：

1. 打开 **MySQL Installer** → 右侧 **Add** → **Applications → MySQL Connector/ODBC** → 一路 Next / Execute；
2. 或者到 MySQL 官网下 `mysql-connector-odbc-8.x-winx64.msi` 双击安装。

> 两条路是等价的，装了 ODBC 驱动就不用碰 QMYSQL 插件编译。

### 第 4 步：检查配置

打开 `backend\config.json`（只需看 `mysql` 这一段，其他保持默认）：

```json
"mysql": {
  "driver": "auto",
  "odbcDriver": "",
  "host": "127.0.0.1",
  "port": 3306,
  "database": "vital_cloud",
  "username": "vital",
  "password": "Vital@2026"
}
```

- 想直接用 root 连，就把 `username` 改成 `root`、`password` 改成你的 root 密码。
- MQTT 这一步先保持匿名：`"mqtt": { "username": "", "password": "" }`。
- 程序找配置文件的顺序：`--config 参数` → 环境变量 `VITAL_CLOUD_CONFIG` → exe 同目录 `config.json` → **源码目录 `backend/config.json`（默认就是这份，改完直接生效，不用重新编译）**。

### 第 5 步：编译

**Qt Creator（推荐）**

1. 文件 → 打开文件或项目 → 选 `vital-cloud\CMakeLists.txt`
2. 勾选 **Desktop Qt 6.10.x MinGW 64-bit** 套件 → 配置项目
3. 点左下角锤子（构建）。构建完成后在构建目录的 `bin\` 下会有 `vital-cloud.exe` 和 `vital-sim.exe`
   （构建目录在哪：Qt Creator 左侧“项目”页里的“构建目录”）

**命令行（备选）**，在项目根目录：

```
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH=C:/Qt/6.10.0/mingw_64
cmake --build build -j
```

（`6.10.0` 按你实际装的版本改；`mingw_64` 目录名也按实际改。）

### 第 6 步：运行

在 `<构建目录>\bin` 下打开 cmd。**直接把 exe 拉进 cmd 跑会提示缺 Qt6Core.dll 之类的 DLL**（Qt Creator 里点运行则会自动配好环境），所以在 cmd 里先加一行 PATH（`6.10.0` 按你实际版本改）：

```
set PATH=C:\Qt\6.10.0\mingw_64\bin;%PATH%
```

（也可以反过来在 `bin` 目录执行 `windeployqt vital-cloud.exe`，把 Qt 的 dll 拷到 exe 旁边，之后就能直接双击运行。）

先跑云端：

```
vital-cloud.exe
```

正常启动时日志（时间是你的当前时间）：

```
[2026-12-24 21:10:02] 配置已加载（MQTT 127.0.0.1:1883，MySQL 127.0.0.1:3306/vital_cloud，HTTP 端口 8080）
[2026-12-24 21:10:02] MySQL 已连接：127.0.0.1:3306 / vital_cloud
[2026-12-24 21:10:02] HTTP 查询接口已监听：http://127.0.0.1:8080/api/health
[2026-12-24 21:10:02] 订阅主题：vital/+/up（QoS 1）
[2026-12-24 21:10:02] [MQTT] 正在连接 127.0.0.1:1883 ...
[2026-12-24 21:10:02] [MQTT] 已连接到 Broker
[2026-12-24 21:10:02] [MQTT] 订阅成功：vital/+/up（QoS 1）
```

再开一个 cmd 跑模拟设备：

```
vital-sim.exe --device device001 --interval 5
```

云端窗口每 5 秒出现一行，就说明链路通了：

```
[2026-12-24 21:10:12] [入库] 设备=device001 ts=1766581812 心率=74 bpm，血氧=97 %，呼吸=15 次/分，体温=36.5 ℃，电量 99 %
[2026-12-24 21:10:12] [HTTP] GET /api/health
```

不想开模拟器的话，用 MQTTX 往 `vital/device001/up` 手动发一条也行（`ts` 换成当前 Unix 秒）：

```json
{"msgId":"manual-1","ts":1766581812,"hr":78,"spo2":96,"resp":18,"temp":36.5,"activity":"still"}
```

## 5. 验证接口

> **照护端网页看板**：`vital-cloud.exe` 跑起来后，直接双击打开 `web/index.html`（五个页面：总览 / 趋势 / 预警 / 数据质量 / 设备）。地址不是 127.0.0.1:8080 时，点页面左下角「云端在线」改地址。说明与扩展方式见 `web/README.md`。

浏览器直接打开这些地址：

- http://127.0.0.1:8080/api/health
- http://127.0.0.1:8080/api/devices
- http://127.0.0.1:8080/api/vital/latest?device=device001
- http://127.0.0.1:8080/api/vital/history?device=device001&limit=5
- http://127.0.0.1:8080/api/vital/stats?device=device001&hours=24
- http://127.0.0.1:8080/api/vital/hourly?device=device001&hours=24 （小时汇总，长时间段曲线用）
- http://127.0.0.1:8080/api/vital/daily?device=device001&days=30 （日级汇总，周/月/年趋势用）
- http://127.0.0.1:8080/api/baseline?device=device001 （个人基线 / 动态阈值，基线每 30 秒刷新）
- http://127.0.0.1:8080/api/alerts?device=device001&limit=10 （预警事件列表）

cmd 里用 `curl.exe`（PowerShell 里 `curl` 是 `Invoke-WebRequest` 的别名，要写 `curl.exe`）：

```
curl.exe "http://127.0.0.1:8080/api/vital/latest?device=device001"
```

### 接口清单

| 接口 | 参数 | 说明 |
|---|---|---|
| `GET /api/health` | — | 服务状态、服务器时间、已运行秒数 |
| `GET /api/devices` | — | 已登记设备列表；`online` = 连接在线（LWT，最近 `onlineWindowSec` 秒有数据兜底）；v0.9 还有 `hwState`（硬件状态）、`dataAgeSec`、`stale`（看门狗：多久没数据 / 是否失联）、`health` / `healthText`（健康 / 警告 / 危险） |
| `GET /api/vital/latest` | `device` 必填 | 某设备最新一条记录 |
| `GET /api/vital/history` | `device` 必填，`from`、`to`（Unix 秒，可省，默认 0 ~ 现在），`limit`（默认 200，最大 2000） | 时间区间内**最近 limit 条**，按时间**升序**返回，方便画曲线 |
| `GET /api/vital/stats` | `device` 必填，`hours`（默认 24，最大 2160） | 最近 N 小时的条数、均值 / 最小 / 最大 |
| `GET /api/vital/hourly` | `device` 必填，`hours`（默认 24，最大 2160） | 小时汇总（v0.3）：每设备每小时每指标的样本数 / 均值 / 最小 / 最大，长时间段曲线用 |
| `GET /api/vital/daily` | `device` 必填，`days`（默认 30，最大 3650） | 日级汇总（v0.4）：每设备每天每指标的样本数 / 均值 / 最小 / 最大，周/月/年趋势用 |
| `GET /api/rejects` | `device` 可省，`limit`（默认 50，最大 500） | 最近被拒收的报文（原因、原文片段、时间），v0.5 |
| `GET /api/rejects/stats` | `hours`（默认 24） | 按拒收原因汇总的计数：`{total, reasons:[{reason,count}]}`，v0.5 |
| `POST /api/device/rename` | `device`、`name` 必填（查询串） | 改设备备注名 `display_name`（≤64 字），v0.5 |
| `GET /api/export` | `device` 必填，`from`、`to`（Unix 秒），`limit`（默认 5 万，最大 20 万） | 按时间段导出原始记录 CSV（带 BOM，Excel 可直接打开），v0.5 |
| `GET /api/baseline` | `device` 可省（不传=所有设备） | 个体化基线：样本数、中心、波动度、上下限、`personalized` 是否已启用个体化阈值 |
| `GET /api/alerts` | `device` 可省，`limit`（默认 50，最大 500） | 预警事件列表（按时间倒序），每条带 `level`/`levelText`、`message` 解释、`acknowledged` 等 |
| `POST /api/alerts/ack` | `id` 必填（查询串，如 `?id=1`） | 确认（标记已读）一条预警；返回 `{ok, id, alreadyAcknowledged}` |
| `POST /api/cmd` | `device`、`type` 必填（查询串）；`set_interval` 还要 `interval`（1~3600） | 云端下发指令（v0.9）：返回 `{ok, command:{cmdId, status, ...}}`；白名单 `set_interval` / `report_now` / `ping` |
| `GET /api/cmd` | `id` 必填 | 单条指令当前状态：`status`（sent / acked / failed / timeout）、`statusText`、`result` 等，v0.9 |
| `GET /api/cmds` | `device` 可省，`limit`（默认 20，最大 200） | 最近指令记录（按时间倒序），v0.9 |

所有响应都是 UTF-8 JSON，`Content-Type: application/json; charset=utf-8`，并带 `Access-Control-Allow-Origin: *`（网页看板可直接跨域 fetch）。
出错时返回 `{"error": "原因"}`：400 参数错、404 没数据 / 接口不存在、405 方法不对、500 数据库错。
写操作有 `POST /api/alerts/ack`、`POST /api/cmd`、`POST /api/device/rename` 三个，其余都是 GET。

确认预警示例：

```
curl.exe -X POST "http://127.0.0.1:8080/api/alerts/ack?id=1"
```

云端指令示例（v0.9，`vital-sim` 收到会执行并回 ack）：

```
curl.exe -X POST "http://127.0.0.1:8080/api/cmd?device=device001&type=set_interval&interval=30"
curl.exe "http://127.0.0.1:8080/api/cmd?id=<上一步返回的 cmdId>"
curl.exe "http://127.0.0.1:8080/api/cmds?device=device001&limit=5"
```

### 响应示例

`/api/vital/latest?device=device001`：

```json
{
    "device": "device001",
    "record": {
        "activity": "still",
        "battery": 99,
        "deviceId": "device001",
        "hr": 74,
        "id": 12,
        "receivedAt": 1766581812,
        "resp": 15,
        "spo2": 97,
        "temp": 36.5,
        "ts": 1766581812,
        "tsText": "2026-12-24 21:10:12"
    }
}
```

`/api/vital/stats?device=device001&hours=24`：

```json
{
    "device": "device001",
    "from": 1766495412,
    "hours": 24,
    "stats": {
        "count": 12,
        "hr":   { "avg": 72.5, "max": 76, "min": 69 },
        "resp": { "avg": 15.0, "max": 17, "min": 13 },
        "spo2": { "avg": 97.0, "max": 98, "min": 96 },
        "temp": { "avg": 36.5, "max": 36.7, "min": 36.4 }
    }
}
```

字段缺失的指标返回 `null`（不会省略键）。

`/api/alerts?device=device001&limit=10`（一条预警的样子）：

```json
{
    "count": 1,
    "device": "device001",
    "alerts": [
        {
            "acknowledged": false,
            "acknowledgedAt": null,
            "alertType": "spo2_low",
            "baselineCenter": 96.5,
            "baselineSpread": 0.8,
            "consecutiveCount": 3,
            "createdAt": 1766600105,
            "deviceId": "device001",
            "direction": -1,
            "id": 1,
            "level": 2,
            "levelText": "警告",
            "message": "血氧饱和度 90% 低于个人动态阈值下限 94%（基线 97%，波动度 0.8，连续 3 次采样）",
            "metric": "spo2",
            "personalized": true,
            "threshold": 94.1,
            "ts": 1766600005,
            "tsText": "2026-12-25 18:15:05",
            "value": 90
        }
    ]
}
```

`/api/baseline?device=device001`：

```json
{
    "baselines": [
        { "center": 96.5, "deviceId": "device001", "highLimit": 98.9, "lowLimit": 94.1,
          "metric": "spo2", "personalized": true, "sampleCount": 30, "spread": 0.8,
          "updatedAt": 1766600100, "windowEndTs": 1766600030, "windowStartTs": 1766590000 },
        { "center": null, "deviceId": "device001", "highLimit": 110, "lowLimit": 50,
          "metric": "hr", "personalized": false, "sampleCount": 0, "spread": null,
          "updatedAt": 1766600100, "windowEndTs": null, "windowStartTs": null }
    ],
    "count": 2,
    "device": "device001"
}
```

## 6. 验收清单（做完这些就算闭环通了）

- [ ] 云端日志出现 `MySQL 已连接` → `HTTP 查询接口已监听` → `[MQTT] 订阅成功：vital/+/up`
- [ ] 模拟器窗口每 5 秒一行 `[发布 #n]`，云端窗口跟着出现 `[入库]`
- [ ] 浏览器打开 `/api/vital/latest?device=device001` 能看到刚入库的数据
- [ ] 脏数据场景：`vital-sim.exe --scenario noisy --count 30`，云端日志同时出现 `[入库]` 和 `[拒收]`（`spo2 超出合理范围 [50, 100]，实测 130` 之类）
- [ ] 去重：MQTTX 用**同一个 ts** 连发两次，第二次云端打印 `[去重] 设备=device001 ts=... 已存在，忽略重复报文`，库里仍只有一行
- [ ] 断线重连：把 Mosquitto 窗口关掉，云端不停打印“5 秒后重连”；重新启动 Mosquitto，几秒后自动恢复 `[MQTT] 订阅成功`

**v0.2 预警引擎验收**（详细步骤见 `docs/alert-engine.md` 第 7 节）

- [ ] 执行过 `sql\upgrade_v0.2.sql`，启动日志出现 `预警引擎已启用：基线每 30 秒刷新一次…`
- [ ] 正常数据跑约 40 秒后，日志出现 `[分析] device001 血氧饱和度 启用个体化阈值：基线 … → 阈值 […]`，`/api/baseline` 的 `personalized` 变 `true`
- [ ] `vital-sim.exe --device device001 --interval 1 --scenario exacerbation --count 100` 跑完，云端出现 `[预警] 设备=device001 类型=spo2_low …` 和 `[通知] 预警已发布到主题 alert/device001/notify`
- [ ] `/api/alerts?device=device001` 能查到预警，`message` 是一句完整的中文解释
- [ ] `curl.exe -X POST "http://127.0.0.1:8080/api/alerts/ack?id=1"` 返回 `"ok": true`，再查 `/api/alerts` 该条 `acknowledged` 变 `true`
- [ ] MQTTX 订阅 `alert/+/notify` 能看到预警 JSON

**v0.3 数据量治理验收**（原理见 `docs/data-volume.md`）

- [ ] 执行过 `sql\upgrade_v0.3.sql`，启动日志出现 `数据清理已启用：原始记录保留 90 天…`
- [ ] 跑一会儿模拟器后，`SELECT * FROM vital_hourly;` 能看到当前这小时的 `sample_count / avg_value / min_value / max_value`，且随入库条数增加而更新
- [ ] 正常数据跑满 20 个小时桶后（真实情况约 20 小时；演示可跳过），日志里的基线出现 `（小时汇总 N 个）`；在那之前是 `（原始样本 N 条）` 的兜底
- [ ] `GET /api/vital/hourly?device=device001&hours=24` 能返回小时汇总
- [ ] 清理：`retention.rawDays` 默认 90 天，启动后每 `checkIntervalSec`（默认 1 小时）检查一次；想立刻验证就把 `rawDays` 临时改成 `1` 并确保库里有超过 1 天的旧数据，日志出现 `[清理] 已删除 … 条` 即生效（验证完记得改回 90）

**v0.4 对齐开题报告验收**（公式与文案见 `docs/alert-engine.md`）

- [ ] 执行过 `sql\upgrade_v0.4.sql`，`SELECT * FROM vital_daily;` 能看到当天数据在更新
- [ ] `GET /api/vital/daily?device=device001&days=30` 能返回日级汇总
- [ ] 重启后日志里 `[分析] … 启用个体化阈值 …` 后的基线与之前略有不同（EWMA 中心代替中位数）；阈值照常生效
- [ ] 样本很少时（新设备刚上线，样本数 < 20）日志出现 `基线建立中：样本 n/20，权重 0.xx，按人群先验加权过渡…`

**v0.5 基础功能验收**（在线状态 / 数据质量 / 设备管理 / 数据导出）

- [ ] 执行过 `sql\upgrade_v0.5.sql`；启动日志多出一行 `订阅成功：vital/+/status`
- [ ] 模拟器启动后后端打印 `[状态] 设备=device001 上线`；把模拟器窗口直接关掉（或跑完 `--count` 自动退出），约 30 秒内打印 `[状态] 设备=device001 离线`；`/api/devices` 的 `online` 随之变化
- [ ] `/api/rejects`、`/api/rejects/stats?hours=24` 能返回数据（先跑一次 `--scenario noisy` 制造拒收）
- [ ] `curl.exe -X POST "http://127.0.0.1:8080/api/device/rename?device=device001&name=my-device"` 返回 `ok:true`，`/api/devices` 里 `displayName` 变了
- [ ] 浏览器打开 `http://127.0.0.1:8080/api/export?device=device001` 能下载 CSV，用 Excel 打开中文正常

数据库里自查（MySQL 客户端里）：

```sql
USE vital_cloud;
SELECT COUNT(*) AS 总条数, MIN(ts), MAX(ts) FROM vital_record;
SELECT * FROM vital_record ORDER BY ts DESC LIMIT 5;
SELECT * FROM vital_hourly ORDER BY bucket_ts DESC LIMIT 8;
SELECT reason, COUNT(*) FROM vital_reject GROUP BY reason;
SELECT * FROM device;
```

## 7. 常见问题

**启动时提示“走 ODBC 方式连接 MySQL 失败”**
按提示检查三件事：MySQL Connector/ODBC 装了没（第 3 步）、MySQL 服务起了没（`services.msc` 里找 `MySQL80`）、`config.json` 里 mysql 的账号密码对不对。最后一条错误原文会打印出来（如 `Access denied for user ...` 就是密码错；`Can't connect to MySQL server ...` 就是服务没起或端口不对）。
如果提示“所有候选 ODBC 驱动名都没找到”，但 ODBC 数据源(64 位) → 驱动程序里明明有——把它的全名原样填到 `config.json` 的 `"odbcDriver"` 里（例如 `"MySQL ODBC 8.0 Unicode Driver"`）。
另外：MySQL 中途重启或闪断后，第一次写库会失败一次，下一次数据到达时程序会自动重连数据库，不用重启。

**启动报“数据库 … 缺少数据表”，或日志写 `Table 'vital_cloud.device_baseline' doesn't exist` / `Table 'vital_cloud.vital_hourly' doesn't exist` / `Table 'vital_cloud.vital_daily' doesn't exist` / `Unknown column ...`**
数据库结构比代码旧。在项目根目录依次执行升级脚本（都可重复执行，不会删已有数据）：

```
mysql -u root -p < sql\upgrade_v0.2.sql
mysql -u root -p < sql\upgrade_v0.3.sql
mysql -u root -p < sql\upgrade_v0.4.sql
mysql -u root -p < sql\upgrade_v0.5.sql
mysql -u root -p < sql\upgrade_v0.7.sql
```

然后重启 `vital-cloud`。v0.2 建 `device_baseline`、重建一直为空的 `alert_event`；v0.3 建 `vital_hourly` 并回填小时汇总；v0.4 建 `vital_daily` 并回填日级汇总；v0.5 给 `device` 表加 `online` / `status_updated_at` 两列；v0.7 给 `device_baseline` 加 `vol_short/vol_long/vol_ratio`、给 `alert_event` 加 `trigger_rule/risk_score/z_score/vol_ratio`。

**直接双击 exe 提示找不到 Qt6Core.dll / Qt6Mqtt.dll 等**
正常。Qt Creator 里运行自动带 PATH；cmd 里跑请先 `set PATH=C:\Qt\6.10.0\mingw_64\bin;%PATH%`，或在 bin 目录跑一次 `windeployqt vital-cloud.exe`。

**启动时提示“找不到可用的数据库驱动”**
`QSqlDatabase::drivers()` 里既没有 QMYSQL 也没有 QODBC，一般说明 Qt 安装不完整；确认 Qt 6.10 套件和 `sqldrivers` 插件目录在。

**想用 QMYSQL 原生驱动（可选，不推荐折腾）**
官方 Windows 包不带，需要装 Qt 源码后用 `qt-cmake` 编译 `qtbase/src/plugins/sqldrivers`（要 MySQL 的 `include` 目录和 `libmysql.lib`）。编好后放回 Qt 的 `plugins\sqldrivers`，装好 QMYSQL 后本程序 `driver: auto` 会自动优先用它。不编也完全不影响毕设。

**`[MQTT] 错误：网络传输错误（地址或端口不可达）` + 每 5 秒重连**
Mosquitto 没启动，或者 1883 端口不是它。回到第 1 步看那个黑窗口是不是还开着；曾出现过“端口被占用、其实是安装版服务在跑”的情况，先 `net stop mosquitto` 再手动起。

**`[MQTT] 错误：用户名或密码错误` / `未授权` / `订阅被 Broker 拒绝`**
你已经把 Broker 改成要账号了（见第 8 节），但 `config.json` 的 `mqtt.username/password` 没改，或 ACL 没给 `backend` 读 `vital/+/up` 的权限。

**`HTTP 端口 8080 监听失败`**
端口被别的程序占了。`netstat -ano | findstr :8080` 看是谁；或者把 `config.json` 的 `http.port` 改成 8081。

**MySQL 报 `Access denied for user 'vital'@'localhost'`**
`create_user.sql` 没执行，或者 `config.json` 里的密码和 SQL 里改过的不一致。

**MySQL 报 `Unknown database 'vital_cloud'`**
`schema.sql` 没执行，或执行时没在项目根目录（找不到 `sql\schema.sql`）。

**CMake 配置时 `Could not find a package configuration file provided by "Qt6Mqtt"`**
Qt 6.10 套件里没勾 Qt MQTT 附加模块：打开 Qt Maintenance Tool → “添加或移除组件” → 展开 `Qt` → `Qt 6.10.x` → 勾上 **Qt MQTT** → 更新。

**Qt Creator 里看不到 MinGW 套件**
Qt Maintenance Tool → 添加或移除组件 → 展开 `Qt` → `Qt 6.10.x` → 勾上对应的 **MinGW 64-bit** 编译器组件（以及 Developer and Designer Tools 里的 MinGW 工具链）。

**密码里有 `;` `{` `}` 之类的字符**
ODBC 连接串会用这些符号做分隔，`config.json` 里的 MySQL 密码别用它们（用字母数字加 `@ _ -` 就好）。

## 8. 打开账号鉴权（闭环跑通后再做）

现在的匿名配置只能在本机调试用。确认闭环通了以后，把 Broker 改成“账号 + 主题权限”：

```bat
cd /d "E:\Program Files\Mosquitto"
mosquitto_passwd.exe -c passwd backend          :: 新建密码文件，按提示输两遍密码
mosquitto_passwd.exe passwd device001           :: 追加设备账号，密码自己定
copy ...\vital-cloud\broker\aclfile "E:\Program Files\Mosquitto\aclfile"
copy ...\vital-cloud\broker\mosquitto.auth.conf "E:\Program Files\Mosquitto\mosquitto.auth.conf"
mosquitto.exe -c mosquitto.auth.conf -v
```

（`mosquitto.auth.conf` 里 `password_file passwd`、`acl_file aclfile` 是相对路径，所以必须**先 cd 到 Mosquitto 目录再启动**。）

然后：

- `backend\config.json`：`mqtt.username` 改 `backend`、`mqtt.password` 填密码，重启 `vital-cloud.exe`
- 模拟器：`vital-sim.exe --device device001 --user device001 --pass 设备密码`
- ACL 规则在 `broker\aclfile`：设备只能写自己的 `vital/device001/up`，后端只读 `vital/+/up`、只写 `alert/+/notify`

## 9. 下一步（按建议顺序）

> v0.2 已完成：个体化动态基线（定时分析）+ 预警引擎 + 预警通知 + 预警查询/确认接口 + 预警下发报文
> v0.3 已完成：小时汇总 `vital_hourly`（写入时增量维护）+ 15 天基线窗口 + 过期数据自动清理，详见 `docs/data-volume.md`
> v0.4 已完成（对齐开题报告）：EWMA 基线中心 + MAD 波动度、冷启动“人群先验↔个人基线”加权迁移、日级汇总 `vital_daily` + `/api/vital/daily`
> v0.5 已完成（基础功能）：设备在线状态（LWT 状态主题 `vital/+/status`）、拒收查询与统计、设备备注名、CSV 导出
> v0.6 已完成（照护端看板）：`web/` 零依赖网页看板（总览 / 趋势 / 预警 / 数据质量 / 设备），原生 JS + 自绘 SVG 图表
> v0.7 已完成（联合判定）：单侧方向 Z + V_k + R_k + L-of-Q 写进 `AlertEngine`（`alert.risk.enabled=true`）；离线仿真对照 + C++ 引擎回放见 `docs/experiment-report.md`、`tools/eval/`
> v0.8 已完成（参数择优，2026-12-29）：对比实验终版（5 种子 × 标准/亚临床两场景）→ `alert.risk` 改 `kJoint` 2.0→1.5、`gammaV` 1.5→1.2、`gateL/gateQ` 3/3→4/5（标准场景误报 0.16→0.07 时段/人天、提前量 +10.3→+13.8 h；亚临床检出 90.8%→100%），见 `docs/experiment-report.md` §8
> v0.9 已完成（云端指令 + 硬件状态 + 看门狗，2026-12-30）：`POST /api/cmd` 下发指令（白名单 `set_interval` / `report_now` / `ping`）→ `cmd/{id}/req` → 设备 `cmd/{id}/ack` → `device_command` 状态 `sent/acked/failed/timeout`（默认 15 秒超时）；`vital/{id}/quality` 硬件状态 → `device.hw_state`；数据超时看门狗（30 秒无数据 → `stale`）+ 三档健康状态（`/api/devices` 的 `health`）；`vital-sim` 支持指令回执。**客户端（Qt 上位机）与固件侧（收 req 回 ack、发 quality）还没做**；已有库要先跑 `sql/upgrade_v0.9.sql`
> v0.91（2026-12-30）：固件接上 v0.9 协议（`cmd/{id}/req` → `cmd/{id}/ack`、`vital/{id}/quality` 上报、手指按压 10 秒 → `finger_off` 暂停采样、按回 `ok`）；采样默认 1 秒、`set_interval` 1~3600；`stale` 对 `finger_off` 豁免。**固件待烧录验证**

1. **看板**：Qt 桌面端 / 网页 / Android 任选，统一调第 5 节的接口（Qt 用 `QNetworkAccessManager`，网页用 `fetch`，Android 也一样）。看板要画的：实时曲线（`/api/vital/history`）、个人基线与阈值带（`/api/baseline`）、预警列表与确认按钮（`/api/alerts` + `POST /api/alerts/ack`）
2. **设备在线状态**：设备用 MQTT 遗嘱消息（LWT）发 `vital/{deviceId}/status`，后端订阅后更新 `device` 表 / 新增 online 字段（`/api/devices` 的 online 就能从“看最后活跃时间”升级成真正的在线状态）
3. **接真机**：端侧固件在 `firmware/esp32s3_vital/`（ESP32-S3：WiFi 接入 + SNTP 对时 + 本地清洗 + 断网缓存补发 + MQTT 上报 QoS1 + LWT 上线/离线状态；数据源目前是模拟的，接传感器只改 `sensor_sim.cpp`），烧录与验收步骤见该目录 `README.md`
4. **数据质量接口**：`vital_reject` 的统计查询（各拒收原因计数），答辩演示“数据清洗”时用
5. **上云**：`docs/deploy-cloud.md`
6. **可选增强**：基线防漂移（剔除预警期样本 / 基线冻结）、预警通知接短信/App、日汇总统计表
