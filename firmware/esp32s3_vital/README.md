# ESP32-S3 端侧固件（esp32s3_vital）

毕设《便携式多生理参数监测仪与云端预警平台》的**设备端**：板子连 WiFi → SNTP 对时 → 按 `docs/protocol.md` 的格式通过 MQTT 上报一条 JSON → 云端入库、算基线、判预警。

现在数据源是**模拟的**（一位“稳定期 COPD 患者”的合理波动），所以**不接任何传感器也能把端 → 云整条链路跑通**；传感器到了以后只改 `sensor_sim.cpp`，主程序一行不动。

> 状态：PlatformIO 编译链接通过（RAM 18.2%、Flash 28.3%）；**2026-12-28 已在真板 ESP32-S3 上烧录跑通**：WiFi 连接、SNTP 对时、MQTT 上报 `vital/device001/up`（QoS 1 已确认）都正常，串口可见 `[采样] … {"msgId":…,"hr":77,"spo2":96,…}` 和 `[上报] 已发布到 vital/device001/up（QoS 1 已确认）`。**待验**：云端 `[入库]` 与看板显示、断网缓存补发、LWT 离线。Arduino IDE 3.x 新内核没条件验；第一次编译/烧录如果报错，把红色报错原文发给 Claude。
>
> **v0.91 新增（待烧录验证）**：下行指令回执（订阅 `cmd/<id>/req`，执行后回 `cmd/<id>/ack`）、硬件状态 `vital/<id>/quality`、手指按压检测（10 秒没按 → `finger_off` 并暂停采样；按回 → `ok` 恢复）。

---

## 1. 模块划分（对着开题报告的“端侧 ≥5 模块”讲）

| 文件 | 模块 | 干什么 |
|---|---|---|
| `wifi_manager.h/.cpp` | 网络接入 | 连 WiFi；断线检测 + 自动重连 + 每 10 秒主动重连（双保险）；打印 IP / 信号强度 |
| `time_sync.h/.cpp` | 时间戳对齐 | SNTP 拿真实 Unix 秒填 `ts`；没对上时间就不上报（避免 1970 年的 `ts` 被云端拒收） |
| `sensor_sim.h/.cpp` | 数据采集 | **当前是模拟数据源**（随机游走）；接真实传感器时只换这个文件 |
| `vital_payload.h/.cpp` | 本地清洗 + 报文组装 | 按协议合理范围剔除明显不可能的指标（如 spo2=130），再拼 UTF-8 JSON，一条约 120 字节 |
| `offline_buffer.h/.cpp` | 断网缓存 | 环形缓冲（默认 60 条 × 192 字节 ≈ 11.5 KB），发不出去就暂存原文（含原 `ts`），重连后按顺序补发 |
| `mqtt_manager.h/.cpp` | MQTT 上报与状态 | `vital/<id>/up`（QoS1 不 retain）；`vital/<id>/status` 上线 `online`（QoS1 retain）；遗嘱 `offline`；订阅下行 `cmd/<id>/req`、回执 `cmd/<id>/ack`、硬件状态 `vital/<id>/quality`（v0.91） |
| `src/` | 内置 MQTT 库 | ArduinoMqttClient 0.1.8 源码原样放在这里（LGPL，见 `src/LICENSE.txt`），**不需要在库管理器里安装** |
| `esp32s3_vital.ino` | 主程序 | 把上面几个模块按状态机串起来：WiFi → 对时 → 补发缓存 → 到点采样上报；另外每 60 秒打一行心跳 |
| `vital_config.h` | 配置 | **烧录前只需要改这一个文件**（WiFi、Broker 地址、设备号、上报间隔） |

一条数据的一生（答辩可以照着讲）：

```
到点采样 SensorSim::read()
  → sanitizeSample()  本地清洗（明显不可能的指标剔除；四个全没了就不发）
  → buildVitalPayload()  拼 JSON（ts 用 SNTP 对过时的 Unix 秒）
  → 在线且无积压？ ──是──► publishTelemetry()  QoS1 等 Broker 回 PUBACK ──► 成功：结束
          │否                                                         └ 失败：入缓存
          └──► 入缓存 OfflineBuffer（满了丢最旧）
                   ↓ 网络恢复后
               drainOffline()  从最旧的开始原样补发，拿到 PUBACK 才从缓存里删
                   ↓
               云端按 (device_id, ts) 唯一键去重 → 入库 → 基线 / 预警
```

---

## 2. 一次性准备（Arduino IDE 2.x）

1. **装 ESP32 开发板支持**：`文件 → 首选项 → 附加开发板管理器网址` 里填
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
   然后 `工具 → 开发板 → 开发板管理器` 搜 **esp32**，装 **esp32 by Espressif Systems**。
2. **选开发板**：`工具 → 开发板 → esp32 → ESP32S3 Dev Module`。
3. **打开** `firmware/esp32s3_vital/esp32s3_vital.ino`。
4. **改 `vital_config.h`**（见第 3 节），保存。

> **MQTT 库不用装**：`src/` 目录里已经放了 ArduinoMqttClient 0.1.8 的源码（`ArduinoMqttClient.h`、`MqttClient.h`、`MqttClient.cpp` + `LICENSE.txt` 原文件），`mqtt_manager.cpp` 用相对路径 `#include "src/ArduinoMqttClient.h"` 直接编译它——所以库管理器下载超时/失败都不影响，整个工程离线可编译。
> 选它而不用更常见的 PubSubClient，是因为 PubSubClient 的 `publish` 只支持 QoS 0，拿不到 Broker 的 PUBACK 确认，做不了“确认送达才从缓存里删”。

### 上传时容易卡住的三个地方

- **端口选哪个 / USB CDC On Boot**：很多 ESP32-S3 开发板有两个 Type-C 口。插在印着 **UART / COM** 的口上（经 CH343/CP2102 串口芯片）→ 端口选新出现那个 COM，`USB CDC On Boot` 保持 `Disabled`；插在印着 **USB** 的口上（直连芯片）→ `USB CDC On Boot` 选 `Enabled`。
- **一直 “Connecting...”**：按一下板子上的 **BOOT** 键不放，再按一下 **RST**，然后松开 BOOT；或上传前按住 BOOT 直到进度条开始走。
- **串口监视器没输出**：右下角波特率选 **115200**；选错了口的话重新确认端口。

---

## 3. 改配置（`vital_config.h`）

| 宏 | 填什么 |
|---|---|
| `WIFI_SSID` / `WIFI_PASSWORD` | 板子要连的 WiFi。**ESP32-S3 只支持 2.4GHz**，5G 热点连不上；手机热点建议改英文名 |
| `MQTT_HOST` | 电脑的**局域网 IPv4**（cmd 里 `ipconfig` 看“IPv4 地址”，如 `192.168.1.7`）。**不能填 `127.0.0.1`**，那是板子自己。上云后填服务器公网 IP |
| `MQTT_PORT` | 默认 `1883` |
| `MQTT_USER` / `MQTT_PASS` | 匿名配置（`allow_anonymous true`）时都留空 `""`；开了鉴权（`vital-cloud/README.md` 第 8 节）时填 `device001` 和它的密码 |
| `DEVICE_ID` | 默认 `device001`。同时是 MQTT clientId；开了鉴权时用户名也是它 |
| `PUBLISH_INTERVAL_SEC` | 上报间隔（秒）。手指按压演示默认 1；日常佩戴可改 60 |
| `OFFLINE_BUFFER_CAPACITY` | 断网能攒多少条。60 条：间隔 10 秒 ≈ 10 分钟，间隔 60 秒 ≈ 1 小时；间隔 1 秒只有 1 分钟 |

> 想让板子连上电脑的 Mosquitto，电脑端还要满足两件事（之前会话已经配过）：
> ① `mosquitto.conf` 里有 `listener 1883 0.0.0.0` 和 `allow_anonymous true`；
> ② Windows 防火墙放行入站 TCP 1883（管理员 PowerShell）：
> `New-NetFirewallRule -DisplayName "MQTT 1883" -Direction Inbound -Protocol TCP -LocalPort 1883 -Action Allow -Profile Private`
> 板子和电脑要在同一个 WiFi（或电脑连同一个手机热点）下。

---

## 4. 跑通验收（照着做，串口监视器里应该看到这些）

先把电脑上三样跑起来：`mosquitto.exe -c mosquitto.conf -v`、MySQL、`vital-cloud.exe`（见根目录 `README.md` 第 4 节）。然后给板子上电，打开串口监视器（115200）：

```
[WiFi] 正在连接 SSID="你的WiFi名" ...
[WiFi] 已连接  IP=192.168.x.x  RSSI=-52 dBm  信道=6
[对时] 成功：Unix 秒 = 1798xxxxxx
[MQTT] 正在连接 Broker 192.168.1.7:1883 ...
[MQTT] 已连接到 Broker（clientId=device001）
[MQTT] 上线状态 vital/device001/status -> online（QoS1 已确认）
[MQTT] 已订阅下行主题 cmd/device001/req（QoS 1）
[采样] #1 ts=1798xxxxxx 123 字节  {"msgId":"device001-1798xxxxxx123","ts":1798xxxxxx,"hr":74,"spo2":97,"resp":15,"temp":36.5,"activity":"still","battery":100}
[上报] 已发布到 vital/device001/up（QoS 1 已确认）
[心跳] 运行 60 秒  堆=xxxxx  WiFi RSSI=-52 dBm  MQTT=在线  缓存=0/60  已发布=6  已丢=0
```

同时：

- `vital-cloud` 窗口出现 `[状态] 设备=device001 上线`，之后每 `PUBLISH_INTERVAL_SEC` 秒一行 `[入库] 设备=device001 ts=... 心率=74 bpm，血氧=97 %，呼吸=15 次/分，体温=36.5 ℃，电量 100 %`
- 浏览器打开 `http://127.0.0.1:8080/api/vital/latest?device=device001` 和 `web/index.html` 能看到数据和在线状态

### 验收 1：断网缓存 + 恢复补发（任务书基本要求第 4 条）

1. 把 Mosquitto 那个黑窗口关掉（`vital-cloud` 不用动），等 30 秒。串口里每隔 5 秒出现
   `[MQTT] 连接失败（错误码 -2：网络层连不上：...），5 秒后重试`，
   并且每到采样点出现 `[缓存] 当前离线或发布未确认，已暂存（1/60 条），连上后按原时间戳补发`。
2. 重新启动 Mosquitto。几秒后串口出现
   `[MQTT] 已连接到 Broker` → `[MQTT] 上线状态 ... -> online` → `[补发] 本轮补发 N 条（原时间戳不变），缓存剩余 0 条，累计发布 ... 条`。
3. `vital-cloud` 窗口会一口气出现 N 行 `[入库]`。注意这些行的 `ts` 是**断网期间那几个采样点的时间**，不是补发时刻——这正是要证明的“保留原时间戳”。看板趋势图上这段时间的曲线是连续的。

> 也可以反过来断 WiFi（把手机热点关掉再开），现象一样：`[WiFi] 连接断开（...），等待自动重连...` → 恢复 → 补发。

### 验收 2：LWT 离线状态（v0.5 的在线状态）

直接把板子断电（拔线或按住 RST），**不要**等 `[心跳]`。约 45 秒后（Broker 等 1.5 倍心跳 30×1.5=45 秒 没收到包，就替设备发遗嘱）`vital-cloud` 打印 `[状态] 设备=device001 离线`，看板“设备”页变离线；板子重新上电后又变回在线。

### 验收 3：云端指令 + 回执（v0.91，`cmd/<id>/req` → `cmd/<id>/ack`）

- 用云端接口发（推荐）：`curl.exe -X POST "http://127.0.0.1:8080/api/cmd?device=device001&type=ping"`
  → 串口打印 `[指令回执] cmdId=... ok pong（已发布）`；`GET /api/cmd?id=<cmdId>` 由 `sent` 变 `acked`。
- 也可以用 MQTTX 往 `cmd/device001/req` 手动发：
  `{"cmdId":"test-1","type":"set_interval","params":{"interval":5},"issuedAt":0,"expireAt":0}`
  → 串口 `[下行] 上报间隔已改为 5 秒…`，并回 `cmd/device001/ack`（MQTTX 订阅它能看到回执）。
- 三种指令：`set_interval`（`params.interval` 1~3600）、`report_now`（立即采一次并上报）、`ping`（回 pong）。
- 同一个 `cmdId` 重复发：不重复执行，只把上次的回执再发一遍；超过 `expireAt` 的指令不执行（回 failed）。

### 验收 4：手指按压 / 硬件状态（v0.91）

- 现在是模拟数据源：`SensorSim::fingerPresent()` 永远返回 true（假装一直按着），所以要等接了真传感器才能看到 `finger_off`；想先看效果，把 `sensor_sim.cpp` 里的 `fingerPresent()` 临时改成 `return false;` 再烧录。
- 连续 10 秒没检测到按压 → 发 `vital/device001/quality`：`{"state":"finger_off","ts":...}`，串口
  `[按压] 10 秒没检测到按压 -> 未佩戴（finger_off），暂停采样`；期间不采样。
- 手指按回去 → 发 `{"state":"ok",...}` → `[按压] 检测到手指按下 -> 恢复采样`，采样恢复。
- 云端：`/api/devices` 的 `hwState` 变 `finger_off`，并且看门狗不会把“未佩戴”判成失联（`stale` 豁免）。注意这不是“离线”——设备还连着网。

---

## 5. 接真实传感器时改哪里

只改 `sensor_sim.cpp` 里的 `SensorSim::begin()`、`SensorSim::read()` 和 `SensorSim::fingerPresent()`（v0.91 手指按压检测：有手指按着返回 true），函数名和 `VitalSample` 结构别动，主程序一行不改：

- **心率 / 血氧**（如 MAX30102）：`s.hasHr = true; s.hr = ...; s.hasSpo2 = true; s.spo2 = ...;`
- **体温**（如 DS18B20 / MLX90614 / NTC）：`s.hasTemp = true; s.temp = ...;`
- **呼吸率**：若没有直接测呼吸的传感器，可以不填（`s.hasResp = false`），报文里就不会出现 `resp` 字段——协议是“四个生理指标至少给一个”
- **活动状态**（如 MPU6050 六轴）：`strcpy(s.activity, "still");`
- **手指按压**：`fingerPresent()` —— 例如 MAX30102 看红外反射强度是否超过阈值；体温传感器看读数是否接近体温（而不是室温）

没接的指标把对应的 `hasXxx` 置 `false`，**不要**填 0 占位（协议明确要求，云端会把 0 当超出范围拒收）。

---

## 6. 答辩可能被追问的几句（人话版）

- **为什么用设备时间当 `ts`，不用服务器收到的时间？**
  因为断网补发的报文要保留**原始采样时刻**。要是用服务器时间，断网 10 分钟再补发，10 条数据全挤在“现在”，趋势和基线就错了。SNTP 只是让设备时钟跟真实时间对齐。
- **既然 MQTT 有 QoS 1，为什么还要自己写断网缓存？**
  QoS 1 的保证只在**一条活着的连接**上有效：数据发出去了、Broker 没收到会重发；可设备断网时连接本身就断了，报文根本送不出去，只能端侧先存着。两者分工：端侧负责“没发出去就别丢”，云端 `(device_id, ts)` 唯一键负责“重发也不重复入库”。
- **为什么 `status` 要 retain，`up` 不 retain？**
  `status` 是设备的**当前状态**，后连上来的订阅者要立刻知道它在不在线，所以保留；`up` 是时序数据，retain 会让新订阅者先收到一条**过期**数据，所以不保留。
- **为什么要在 PUBACK 之后才从缓存里删？**
  否则“发出去了但 Broker 没收到”这条就丢了。宁可多发一次（云端去重），不可漏一条。
- **为什么用 ArduinoMqttClient 不用 PubSubClient？**
  PubSubClient 的 `publish` 只支持 QoS 0，拿不到 PUBACK 确认；这个库 `endMessage()` 会等 PUBACK，返回 1 才算送达。
- **你们端侧算不算“个体化判断”？**
  不算。端侧只做“宽范围的本地清洗”（挡住明显不可能的伪迹），真正“正不正常”的个体化动态阈值在云端算——这也是“云端记得久、改得起”的意义：阈值改云端就生效，不用刷固件。

---

## 7. 已知边界（别说成做了）

- **没有接真实传感器**：现在是模拟数据源，链路验证用。
- **断网缓存在 RAM 里**：断网但设备不掉电都能补发；**断电会清空**。要掉电保持可以换 NVS / LittleFS，目前没做。
- **没有 TLS**：现在连 1883 明文（局域网 / 内网演示够用）；公网部署建议后续上 8883 + 证书。
- **没有掉线自动重连退避曲线**：现在是固定 5 秒重试，够用。
- **上报间隔默认 1 秒**（手指按压演示用；日常佩戴可改 60）。
