# 预警引擎与个体化基线（v0.4）

这是云端后端的第二个模块：把「入库的生理指标」变成「个体化动态阈值预警」。

## 1. 一图看流程

```
MQTT 收到记录 → 解析/校验 → 写入 vital_record → recordStored 信号
                                                      │
                                                      ▼
                                              AlertEngine.evaluate
              ┌───────────────────────────────────────┴────────────────────────┐
              │ 对 hr / spo2 / resp / temp 逐项：                               │
              │   ① 取基线 BaselineService（内存缓存）                          │
              │      已有基线 → 比 [lowLimit, highLimit]                        │
              │      （冷启动期：阈值是 人群先验 ↔ 个人基线 的加权混合）          │
              │   ② 连续越界计数 ≥ persistCount(3) 才报；中途回到范围内就清零     │
              │   ③ 分级：危急值→3 级；越界幅度 ≥1 个波动度→2 级；否则→1 级       │
              │   ④ 冷却：同方向、冷却期内且级别没升 → 不重复报                  │
              │   ⑤ 写 alert_event（含中文解释 message）→ alertRaised 信号      │
              └──────────────────────────────┬────────────────────────────────┘
                                             ▼
                                     AlertNotifier
                              MQTT 发布 alert/{deviceId}/notify

定时分析 BaselineService：每 analysisIntervalSec(30s) 把窗口内的样本重算一遍
   → 优先取 vital_hourly 小时均值（15 天 = 最多 360 个桶），桶不够时退回原始样本
   → EWMA 做基线中心 + MAD 做波动度 → 冷启动期按权重混合人群先验
   → 动态阈值 → upsert 到 device_baseline → 更新内存缓存
```

## 2. 个体化基线的算法

对每台设备、每个指标（hr / spo2 / resp / temp）：

1. **取样本**：优先取 `vital_hourly` 里近 `windowHours`（默认 360 小时 = 15 天）的小时均值——15 天最多 360 个桶，与采样频率无关（v0.3）；如果小时桶还不够 `minSamples` 个（新设备刚上线），退回 `vital_record` 里最近的 `maxSamples`（默认 5000）条原始样本。两种来源后面几步算法相同；
2. **基线中心** `center` = 样本（按时间正序）的**指数加权移动平均 EWMA**：`S₁=x₁`，`S_t = α·x_t + (1−α)·S_{t−1}`。α 可在 config 里用 `ewmaAlpha` 指定；不指定则取 `α = 2/(n+1)`（等效“跨度为 n 的窗”）。越新的数据权重越大，基线能跟着病情进展漂移（开题报告：基线估计——指数加权移动平均）；
3. **波动度** `spread` = 1.4826 × MAD（中位绝对偏差，对中位数），再取 `max(spread, minSpread[指标])` 作为下限，防止样本太"整齐"导致阈值过窄；
4. **冷启动加权迁移**：个体化权重 `w = min(1, 样本数 / minSamples)`。`center = w·EWMA + (1−w)·人群中心`，`spread = w·个体波动度 + (1−w)·人群波动度`（人群中心/波动度由 `population` 区间反推：中心=(low+high)/2，波动度=(high−low)/(2·kSigma)）。w=0 时阈值就是人群通用参考，w 到 1 时完全是个体阈值，中间平滑过渡（开题报告：由人群先验向个体阈值平滑迁移的加权策略）；`personalized` 在 w=1（样本数 ≥ minSamples）时置 true；
5. **动态阈值** = `[center − kSigma × spread, center + kSigma × spread]`（kSigma 默认 3.0），再夹到生理硬边界内（hr 20~250，spo2 50~100，resp 4~60，temp 30~43）。

> **为什么这么做**：COPD 患者个体差异很大——有人静息 SpO2 常年 92%，按人群 "<90 才报警" 会漏报；也有人常年 88%，按 "<90" 会天天误报。用**本人近期数据的中位数 ± 3 倍波动度**当判据，就是论文里说的"预警判据由人群统计值转向个体自身基线"。
>
> 用测试数据算过：30 条 SpO2 样本 96 / 97 交替（时间正序）→ EWMA 中心 ≈96.45，MAD 还原后取 0.8，阈值 ≈[94.0, 98.8]；只有 5 条样本时 w=0.25，阈值会被拉回人群与个人的中间（≈[91.0, 99.7]）。

基线结果写进 `device_baseline` 表（每设备每指标一行，主键 `(device_id, metric)`），同时在内存缓存一份给预警引擎用；每次刷新有变化时在日志打一行 `[分析] ... 启用个体化阈值：基线 97%，波动度 0.8 → 阈值 [94, 99]`。

## 3. 预警判定规则

| 概念 | 规则 |
|---|---|
| 越界方向 | 值 < 下限 → `direction=-1`；值 > 上限 → `direction=+1` |
| 持续确认 | 同一方向**连续** `persistCount`（默认 3）次越界才报；中间有一次回到范围内，计数清零 |
| 分级 | 命中 `critical`（危急值）→ **3 严重**；越界幅度 ≥ 1 个 `spread` → **2 警告**；否则 **1 提示**；还没个体化时（走通用阈值）至少 2 级 |
| 冷却 | 同一设备同一指标、同方向，冷却 `cooldownSec`（默认 300 秒）内**不再重复报**；但级别升高（如 2→3）允许立即再报 |
| 预警类型 | `{metric}_{low 或 high}`，共 8 种：`hr_low`、`hr_high`、`spo2_low`、`spo2_high`、`resp_low`、`resp_high`、`temp_low`、`temp_high` |

默认阈值一览（config.json 的 `alert.population` 与 `alert.critical`）：

| 指标 | 人群通用参考 [low, high]（基线建立中兜底） | 危急值 [low, high]（直接 3 级） |
|---|---|---|
| hr | 50 ~ 110 | ≤40 或 ≥150 |
| spo2 | 90 ~ 100 | ≤85 |
| resp | 8 ~ 30 | ≤6 或 ≥40 |
| temp | 35.5 ~ 37.5 | ≤35.0 或 ≥39.5 |

## 4. 预警解释（message）

每条预警都带一句人能看懂的话，三种口径：

- 个体化（w=1）：`血氧饱和度 90% 低于个人动态阈值下限 94%（基线 96%，波动度 0.8，连续 3 次采样）`
- 冷启动过渡期（0<w<1）：`血氧饱和度 90% 低于当前动态阈值下限 91%（个人基线建立中：样本 5/20，权重 0.25，正从人群参考向个人基线加权过渡，连续 3 次采样）`
- 完全没有样本（w=0）：`血氧饱和度 88% 低于通用参考阈值 90%（个人基线建立中：样本 0/20，暂按人群通用阈值判定，连续 3 次采样）`

## 5. 配置项（`backend/config.json` 的 `alert` 段）

```json
"alert": {
  "enabled": true,
  "analysisIntervalSec": 30,
  "windowHours": 360,
  "minSamples": 20,
  "maxSamples": 5000,
  "kSigma": 3.0,
  "ewmaAlpha": 0.0,
  "minSpread": { "hr": 3.0, "spo2": 0.8, "resp": 1.0, "temp": 0.15 },
  "population": { "hr": {"low": 50, "high": 110}, "spo2": {"low": 90, "high": 100},
                  "resp": {"low": 8, "high": 30}, "temp": {"low": 35.5, "high": 37.5} },
  "critical":   { "hr": {"low": 40, "high": 150}, "spo2": {"low": 85, "high": 100},
                  "resp": {"low": 6, "high": 40}, "temp": {"low": 35.0, "high": 39.5} },
  "persistCount": 3,
  "cooldownSec": 300,
  "notifyTopic": "alert/{deviceId}/notify"
}
```

- 改完重启 `vital-cloud` 即生效（不用重新编译）
- `enabled: false` 则整条预警链路关闭，只做入库

## 6. 预警的三个出口

1. **数据库** `alert_event`：一行一条，字段见 `sql/schema.sql`（metric、direction、level、value、threshold、baseline_center、baseline_spread、personalized、consecutive_count、message、acknowledged…）
2. **HTTP**：`GET /api/alerts?device=device001&limit=50`、`POST /api/alerts/ack?id=1`、`GET /api/baseline?device=device001`
3. **MQTT**：发布到 `alert/{deviceId}/notify`（QoS 1），载荷示例：

```json
{"alertId":1,"deviceId":"device001","ts":1766600005,"alertType":"spo2_low","metric":"spo2",
 "direction":-1,"level":2,"levelText":"警告","value":90,"threshold":94.1,"baselineCenter":96.5,
 "baselineSpread":0.8,"personalized":true,"consecutiveCount":3,
 "message":"血氧饱和度 90% 低于个人动态阈值下限 94%（基线 97%，波动度 0.8，连续 3 次采样）"}
```

## 7. 怎么验收（建议 interval=1 秒，两分钟看完）

1. 升级数据库（新表 + 重建 alert_event）：

   ```
   mysql -u root -p < sql\upgrade_v0.2.sql
   ```

2. 重新构建、重启 `vital-cloud`，日志应有：

   ```
   预警引擎已启用：基线每 30 秒刷新一次，kSigma=3，连续 3 次越界报警，冷却 300 秒
   ```

3. 先喂正常数据让基线建立（约 40 秒）：

   ```
   vital-sim.exe --device device001 --interval 1 --count 45
   ```

   等日志出现 `[分析] device001 血氧饱和度 启用个体化阈值：基线 … → 阈值 […, …]`（hr / resp / temp 同理）。

4. 换恶化场景（前 60 条正常、之后 30 条内血氧降到 88%、心率升到 100、呼吸升到 24、体温到 37.4）：

   ```
   vital-sim.exe --device device001 --interval 1 --scenario exacerbation --count 100
   ```

   后端日志应依次出现：

   ```
   [预警] 设备=device001 类型=spo2_low 级别=2（警告） 血氧饱和度 …低于个人动态阈值下限 …
   [通知] 预警已发布到主题 alert/device001/notify（alertId=1）
   ```

5. 浏览器 / curl 看结果：

   ```
   curl.exe "http://127.0.0.1:8080/api/alerts?device=device001&limit=10"
   curl.exe "http://127.0.0.1:8080/api/baseline?device=device001"
   curl.exe -X POST "http://127.0.0.1:8080/api/alerts/ack?id=1"
   ```

## 8. 已知限制（后续可继续补）

- 数据量治理（小时汇总、15 天窗口、过期清理）见 `docs/data-volume.md`
- 基线窗口包含所有样本，**长期恶化会让基线慢慢漂移**；可加"排除预警期样本 / 基线冻结"策略
- 连续计数与冷却记忆在内存里，重启 `vital-cloud` 后清零（已入库的预警不受影响）
- 通知只发 MQTT 主题，还没接短信 / App 推送通道；Broker 断线时这条通知会丢（预警已入库可查）
- 设备在线状态（LWT `vital/{id}/status`）还没接
- 按单设备单用户设计，没有账号体系
