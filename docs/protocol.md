# 数据协议（v0.2）

这份文档是**设备端固件**和**云端**之间的约定。板子到手写固件时，照这份来；用模拟器 `vital-sim` 也是发同样格式。

## 1. MQTT 主题

| 主题 | 方向 | 谁发 / 谁收 | 状态 |
|---|---|---|---|
| `vital/{deviceId}/up` | 设备 → 云端 | 设备发布；后端订阅 `vital/+/up` | **已实现** |
| `vital/{deviceId}/status` | 设备 → 云端 | 设备在线状态（online / offline）；后端订阅 `vital/+/status` 更新 `device.online` | **已实现（v0.5）** |
| `cmd/{deviceId}/#` | 云端 → 设备 | 下行配置（采样间隔等） | 预留 |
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

## 6. 给设备端固件的对接要点（板子到手后）

1. **先对时**：ESP8266/ESP32 用 SNTP 拿 Unix 秒再填 `ts`；没对时之前发的数据 ts 会是 1970 年，会被云端拒收。
2. **主题写死**：`vital/<你的设备号>/up`，设备号与烧录时写的账号一致。
3. **QoS 1，不要 retain**：遥测数据不需要保留消息（retain），否则新订阅者会收到一条过期数据。
4. **断网缓存补发**：断网时把报文（含原 `ts`）存在本地环形缓冲，重连后原样补发；云端靠 `(device_id, ts)` 唯一键自动去重，不会重复入库。
5. **先别急着烧录**：先用 MQTTX 往 `vital/device001/up` 手动发一条第 2 节的示例 JSON，云端 `[入库]` 了再调固件。
6. **clientId**：真机用 `deviceId` 本身即可；不要和云端后端（`vital-cloud-backend`）或模拟器的 clientId 冲突。
