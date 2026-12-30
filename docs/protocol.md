# 数据协议（v0.91）

这份文档是**设备端固件**和**云端**之间的约定。板子到手写固件时，照这份来；用模拟器 `vital-sim` 也是发同样格式。

## 1. MQTT 主题

| 主题 | 方向 | 谁发 / 谁收 | 状态 |
|---|---|---|---|
| `vital/{deviceId}/up` | 设备 → 云端 | 设备发布；后端订阅 `vital/+/up` | **已实现** |
| `vital/{deviceId}/status` | 设备 → 云端 | 设备在线状态（online / offline）；后端订阅 `vital/+/status` 更新 `device.online` | **已实现（v0.5）** |
| `vital/{deviceId}/quality` | 设备 → 云端 | 设备硬件状态（ok / finger_off / sensor_fault）；后端订阅 `vital/+/quality` 写 `device.hw_state` | **已实现（v0.9）** |
| `cmd/{deviceId}/req` | 云端 → 设备 | 云端下发指令（set_interval / report_now / ping）；后端发布，设备订阅 | **已实现（v0.9）** |
| `cmd/{deviceId}/ack` | 设备 → 云端 | 设备执行回执；后端订阅 `cmd/+/ack` 更新 `device_command.status` | **已实现（v0.9）** |
| `alert/{deviceId}/notify` | 云端 → 用户 | 预警推送；后端由 AlertNotifier 发布 | **已实现（v0.2）** |

`deviceId` 规则：字母、数字、下划线、连字符，长度 1~32，例如 `device001`、`home-01`。

**状态主题（v0.5）**：载荷为纯文本 `online` / `offline`（也接受 `{"status":"online"}`），建议 QoS 1、retain=true。
设备连上 Broker 后主动发 `online`，并设置 LWT 遗嘱（`vital/{deviceId}/status` → `offline`）——设备异常掉线时由 Broker 代发 `offline`。
后端收到后更新 `device.online` 并打日志 `[状态] 设备=device001 上线/离线`；`/api/devices` 的 `online` 优先取这个值，设备从没上报过状态时退回“最近 120 秒有数据算在线”。

## 2. 上行报文（`vital/{deviceId}/up` 的载荷，UTF-8 JSON 对象）

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `ts` | 整数 | 是 | **设备时间**，Unix 秒（10 位）。若误传 13 位毫秒，云端会自动除以 1000 兼容 |
| `hr` | 整数 | 否 | 心率，bpm，合理范围 20 ~ 250 |
| `spo2` | 整数 | 否 | 血氧饱和度，%，合理范围 50 ~ 100 |
| `resp` | 整数 | 否 | 呼吸率，次/分，合理范围 4 ~ 60 |
| `temp` | 小数 | 否 | 体温，℃，合理范围 30.0 ~ 43.0（保留一位小数） |
| `activity` | 字符串 | 否 | 活动状态，如 `still` / `walk` / `rest`，最多 16 字符 |
| `battery` | 整数 | 否 | 设备电量，%，0 ~ 100 |
| `msgId` | 字符串/数字 | 否 | 设备侧消息编号，便于追溯（如 `device001-1766581812345`） |

规则：

- 四个生理指标 `hr / spo2 / resp / temp` **至少给一个**，没有的字段直接不要写（或写 `null`），不要写 0 占位。
- 小数会被四舍五入成整数（hr / spo2 / resp / battery）；`temp` 保留 1 位小数。
- 报文控制在 256 字节以内（ESP8266 的 PubSubClient 默认包长限制），本格式一条约 110 字节。

示例：

```json
{"msgId":"device001-1766581812345","ts":1766581812,"hr":74,"spo2":97,"resp":15,"temp":36.5,"activity":"still","battery":99}
```

## 3. 云端处理流程

```
收到消息
  ├─ 主题不是 vital/{deviceId}/up（或 deviceId 不合法） → 拒收
  ├─ JSON 解析失败 / 缺 ts / 字段类型不对 / 没有任何生理指标 → 拒收
  ├─ 范围校验不过（伪迹、电极脱落、时钟未对时） → 拒收
  │     以上“拒收”都会写进 vital_reject 表并打印 [拒收] 日志
  ├─ (device_id, ts) 已存在 → 视为断网重传/重复发布，忽略（打印 [去重]）
  └─ 写入 vital_record，刷新 device 表的 last_seen → 打印 [入库]
        └─（v0.2）recordStored → 预警引擎按个体化动态阈值判定 → 命中写 alert_event 并发布 alert/{deviceId}/notify
```

拒收原因（`vital_reject.reason`）示例：

- `主题不符合规范 vital/{deviceId}/up：xxx`
- `JSON 解析失败：...（偏移 N）`
- `缺少合法的 ts 字段（设备时间，Unix 秒）`
- `hr 超出合理范围 [20, 250]，实测 0`
- `spo2 超出合理范围 [50, 100]，实测 130`
- `ts=... 比服务器时间超前超过 1 天，疑似设备时钟未对时`

> 注意“范围校验”和“预警阈值”是两码事：这里的范围很宽，只是把明显不可能的数据挡在库外；
> 预警用的是另一套更窄、因人而异的**个体化动态阈值**（见 `docs/alert-engine.md`）。

## 4. 数据库表（同 `sql/schema.sql`）

| 表 | 作用 | 关键字段 |
|---|---|---|
| `device` | 设备登记（收到第一条数据自动建行） | `device_id` PK、`display_name`、`last_seen_ts`、`last_seen_at` |
| `vital_record` | 生理指标时序数据 | `id` PK、`device_id`、`ts`、`hr`、`spo2`、`resp`、`temp`、`activity`、`battery`、`raw_json`、`received_at`；**唯一键 `(device_id, ts)`** 用来去重 |
| `vital_hourly` | 小时汇总（v0.3 写入时增量维护；15 天个体化基线从这里算） | `device_id`+`bucket_ts`+`metric` PK、`sample_count`、`avg_value`、`min_value`、`max_value` |
| `vital_daily` | 日级汇总（v0.4）；按本地日历日（`day_ts` = 当天 0 点 Unix 秒） | 同 `vital_hourly`，主键 `device_id`+`day_ts`+`metric` |
| `vital_reject` | 被拒收的报文留底 | `device_id`、`topic`、`payload`、`reason`、`received_at` |
| `device_baseline` | 个体化动态基线（定时分析产出，每设备每指标一行） | `device_id`+`metric` PK、`sample_count`、`center`、`spread`、`low_limit`、`high_limit`、`personalized`、`updated_at` |
| `alert_event` | 预警事件（v0.2 起由预警引擎写入） | `device_id`、`ts`、`alert_type`、`metric`、`direction`、`level`、`value`、`threshold`、`baseline_center`、`baseline_spread`、`personalized`、`consecutive_count`、`message`、`acknowledged` |
| `device_command` | 云端下发的控制指令与设备回执（v0.9） | `cmd_id` PK、`device_id`、`type`、`params`、`status`（sent / acked / failed / timeout）、`issued_at`、`sent_at`、`acked_at`、`result` |

`ts` 存的是设备上报的 Unix 秒（`BIGINT`），`received_at` 是服务端时间（`DATETIME(3)`）。用 epoch 秒而不是 `DATETIME` 存设备时间，是为了不牵扯时区，将来换时序库也平滑。

## 5. 预警下发报文（`alert/{deviceId}/notify`，v0.2）

云端（AlertNotifier）发布的 JSON，QoS 1、不 retain：

| 字段 | 说明 |
|---|---|
| `alertId` | 对应 `alert_event.id` |
| `deviceId`、`ts` | 设备编号、触发时刻（设备时间 Unix 秒） |
| `alertType` | `hr_low` / `hr_high` / `spo2_low` / `spo2_high` / `resp_low` / `resp_high` / `temp_low` / `temp_high` |
| `metric`、`direction` | 指标；-1 低于下限，+1 高于上限 |
| `level`、`levelText` | 1 提示 / 2 警告 / 3 严重 |
| `value`、`threshold` | 实测值、被突破的阈值 |
| `baselineCenter`、`baselineSpread`、`personalized` | 当时基线中心、波动度、是否按个体化阈值判定 |
| `consecutiveCount` | 连续越界次数 |
| `message` | 可读的预警解释（同 `alert_event.message`） |

示例：

```json
{"alertId":1,"deviceId":"device001","ts":1766600005,"alertType":"spo2_low","metric":"spo2",
 "direction":-1,"level":2,"levelText":"警告","value":90,"threshold":94.1,"baselineCenter":96.5,
 "baselineSpread":0.8,"personalized":true,"consecutiveCount":3,
 "message":"血氧饱和度 90% 低于个人动态阈值下限 94%（基线 97%，波动度 0.8，连续 3 次采样）"}
```

生成规则（基线算法、分级、持续确认、冷却）见 `docs/alert-engine.md`。

## 6. 设备硬件状态（`vital/{deviceId}/quality`，v0.9）

**状态**，不是事件：设备只在硬件状态**变化**时发一条（别每个采样都刷）。QoS 1，建议 retain=true。

| 字段 | 说明 |
|---|---|
| `state` | `ok` 正常 / `finger_off` 手指脱落（未佩戴）/ `sensor_fault` 传感器故障 |
| `ts` | 设备时间，Unix 秒（可省，省了用云端收到的时间） |

示例：`{"state":"finger_off","ts":1767000000}`

云端收到后写 `device.hw_state / hw_state_ts / hw_state_at`，打日志 `[硬件状态] 设备=device001 状态=finger_off（未佩戴）`；
`/api/devices` 里能看到 `hwState / hwStateTs / hwStateAt`。硬件状态**不参与判定**（封板的预警逻辑不动），它负责回答“数据为什么不可信”。

**固件 v0.91 的行为**：每轮判断“当前有没有按压”（状态量，不是“电平有没有变化”）；连续 10 秒没按压 →
发 `{"state":"finger_off"}` 并暂停采样；按回来 → 发 `{"state":"ok"}` 并恢复采样。**未佩戴 ≠ 离线**：设备仍连着网，
不要因为没按压就发 offline/关机。

## 7. 云端指令（`cmd/{deviceId}/req` → `cmd/{deviceId}/ack`，v0.9）

链路：客户端 `POST /api/cmd` → 云端校验 + 写 `device_command`（`status=sent`）→ 发 `cmd/{deviceId}/req`（QoS 1，**不 retain**）
→ 设备执行 → 发 `cmd/{deviceId}/ack` → 云端改 `status` 为 `acked` / `failed`；超过 `command.timeoutSec`（默认 15 秒）没回执 → `timeout`。

**req 载荷**（云端 → 设备）：

| 字段 | 说明 |
|---|---|
| `cmdId` | 指令编号（UUID），回执必须原样带回 |
| `type` | `set_interval` / `report_now` / `ping` |
| `params` | 参数对象：`set_interval` 为 `{"interval":30}`（1~3600 秒），其余为 `{}` |
| `issuedAt` | 下发时间，Unix 秒 |
| `expireAt` | 过期时间，Unix 秒；设备收到时已过期就不执行（回 `failed`）。云端的取值 = `issuedAt + command.timeoutSec + 60`——多出的 60 秒是给设备时钟偏差的宽限（实测设备时钟比电脑快过 ~26 秒） |

示例：`{"cmdId":"6f1c...","type":"set_interval","params":{"interval":30},"issuedAt":1767000000,"expireAt":1767000015}`

**ack 载荷**（设备 → 云端）：

| 字段 | 说明 |
|---|---|
| `cmdId` | 原样带回 |
| `status` | `ok` 执行成功 / `failed` 拒绝或执行失败 |
| `detail` | 说明文字（可省） |
| `state` | 可选：设备回报的当前状态，如 `{"interval":30}` |
| `ts` | 设备时间，Unix 秒 |

示例：`{"cmdId":"6f1c...","status":"ok","detail":"上报间隔已改为 30 秒","state":{"interval":30},"ts":1767000001}`

设备端要求：**按 `cmdId` 幂等**（QoS 1 可能重投，同 cmdId 重复收到就再回一次 ack，别重复执行）；过期指令不执行。
`device_command.status`：`sent` 已下发等回执 / `acked` 设备已确认 / `failed` 设备执行失败 / `timeout` 超时未确认。

**HTTP 接口（v0.9）**：

| 接口 | 说明 |
|---|---|
| `POST /api/cmd?device=device001&type=set_interval&interval=30` | 下发指令（`type` 白名单：set_interval / report_now / ping；set_interval 必须带 interval=1~3600）。成功返回 `{ok:true, command:{...}}` |
| `GET /api/cmd?id=...` | 查一条指令的当前状态（`status` / `statusText` / `result` …） |
| `GET /api/cmds?device=device001&limit=20` | 最近指令记录（不传 device = 所有设备） |

## 8. 设备状态字段（`/api/devices`，v0.9 新增）

| 字段 | 说明 |
|---|---|
| `online` | 连接在线（来自 `vital/{id}/status`：上线状态 + LWT 遗嘱离线） |
| `hwState` / `hwStateTs` / `hwStateAt` | 设备硬件状态（来自 `vital/{id}/quality`），NULL = 从未上报 |
| `dataAgeSec` | 距今最近一条有效数据多少秒（NULL = 从没收到过数据） |
| `stale` | 云端看门狗：`dataAgeSec > watchdog.timeoutSec`（默认 30 秒）→ 失联，需要检修。**和 `online` 是两回事**：LWT 看连接断没断，看门狗看“连着但没数据”。**v0.91 豁免**：`hwState == finger_off`（明确报了未佩戴）时 `stale` 恒为 `false`——没数据是正常的，不算失联 |
| `health` / `healthText` | 三档健康状态：`healthy` 健康 / `warning` 警告 / `danger` 危险。由该设备**未确认**预警的最高等级派生：3 级 → danger；1/2 级（提示/警告）→ warning；没有未确认预警 → healthy |

响应顶层带 `onlineWindowSec` 和 `watchdogTimeoutSec`，客户端不用猜阈值。

## 9. 给设备端固件的对接要点（板子到手后）

1. **先对时**：ESP8266/ESP32 用 SNTP 拿 Unix 秒再填 `ts`；没对时之前发的数据 ts 会是 1970 年，会被云端拒收。
2. **主题写死**：`vital/<你的设备号>/up`，设备号与烧录时写的账号一致。
3. **QoS 1，不要 retain**：遥测数据不需要保留消息（retain），否则新订阅者会收到一条过期数据。
4. **断网缓存补发**：断网时把报文（含原 `ts`）存在本地环形缓冲，重连后原样补发；云端靠 `(device_id, ts)` 唯一键自动去重，不会重复入库。
5. **先别急着烧录**：先用 MQTTX 往 `vital/device001/up` 手动发一条第 2 节的示例 JSON，云端 `[入库]` 了再调固件。
6. **clientId**：真机用 `deviceId` 本身即可；不要和云端后端（`vital-cloud-backend`）或模拟器的 clientId 冲突。
7. **指令回执（v0.9）**：设备只订阅 `cmd/<deviceId>/req`（别订阅 `cmd/<deviceId>/#`，否则自己发的 ack 也会收到）；收到 req 执行后发 `cmd/<deviceId>/ack`；`cmdId` 去重，过期不执行。
