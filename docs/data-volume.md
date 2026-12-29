# 数据量估算与分层存储（v0.3）

> 担心“一直佩戴、数据越来越多，MySQL 扛不住”——这一页把账算清楚，并说明现在这套代码是怎么处理的。

## 1. 一天到底有多少行

一条报文在 `vital_record` 里是**一行**，同时带 hr / spo2 / resp / temp 四个指标（不是每个指标一行）。
所以每天的行数 = 每天的测量次数：

| 采样间隔 | 每天行数 | 15 天行数 | 一年行数 | 一年约占（含索引、raw_json） |
|---|---|---|---|---|
| 1 分钟 | 1,440 | 2.2 万 | 52.6 万 | 约 150 MB |
| 5 秒 | 17,280 | 26 万 | 630 万 | 约 2 GB |
| 1 秒 | 86,400 | 130 万 | 3,150 万 | 约 9 GB |

家用 COPD 居家监护一般 1 分钟或 5 分钟一次，属于上表第一、二行——对 InnoDB 来说很轻松。
即便是 1 秒一次，一年 3000 万行带 `(device_id, ts)` 唯一索引的单表也是常规量级；真正会拖垮的不是行数，而是**全表扫描**和**从不清理**。

## 2. 三层结构

```
                写入（每条记录）
                       │
                       ▼
① 原始层  vital_record        一行一条原始记录；保留 retention.rawDays 天（默认 90 天）
                       │  入库成功时顺手增量汇总（addHourlySamples）
                       ▼
② 小时汇总层 vital_hourly     每设备 × 每小时 × 每指标 一行：sample_count / avg / min / max
                       │      量：24 行/天/指标 → 一年 8,760 行/指标，几乎不会增长成负担
                       ▼
②' 日级汇总层 vital_daily     每设备 × 每天（本地日历日）× 每指标 一行：同 4 个统计量
                       │      量：1 行/天/指标 → 一年 365 行/指标；给周/月/年趋势查询用
                       ▼
③ 基线       device_baseline   从近 windowHours（默认 360 小时 = 15 天）的小时汇总算
                              15 天窗口 = 最多 360 个桶，查一次只读 360 行
```

- **实时预警**仍然用单条原始记录和阈值比较，不受汇总影响。
- **个体化基线**读的是 `vital_hourly` 的小时均值：15 天的 360 个桶做“EWMA 中心 ± 3×MAD”，与采样频率无关（1 秒采和 1 分钟采都得到 360 个点），查询量极小。
- **新设备刚上线**：小时桶还不够 `minSamples`（20 个）时，自动退回最近的原始样本（最多 `maxSamples` 条）来算基线——刚装上也能用上个体化阈值；攒够小时桶后自动切到小时汇总。
- **日级汇总**（v0.4，对齐开题报告“按小时与按日调度 / 小时级与日级粒度”）：`vital_daily` 按本地日历日归桶（`day_ts` = 当天 0 点 Unix 秒），用 `GET /api/vital/daily` 查周/月/年趋势。

## 3. 写入时的费用

每条通过校验的记录入库后，`IngestService` 会调用 `DatabaseManager::addHourlySamples()` 和 `addDailySamples()`：
对记录里出现的每个指标各做一次 UPSERT（两张表同样的 SQL 结构）：

```sql
INSERT INTO vital_hourly (device_id, bucket_ts, metric, sample_count, avg_value, min_value, max_value)
VALUES (?, ?, ?, 1, ?, ?, ?)
ON DUPLICATE KEY UPDATE
  avg_value = (avg_value * sample_count + VALUES(avg_value)) / (sample_count + 1),
  min_value = LEAST(min_value, VALUES(min_value)),
  max_value = GREATEST(max_value, VALUES(max_value)),
  sample_count = sample_count + 1;
```

也就是每来一条记录，最多多 8 条小 SQL（小时桶 + 日桶各 4 条，同一行反复更新），1 分钟 / 5 秒 / 1 秒的节奏都完全吃得下。
小时桶 `bucket_ts = (ts DIV 3600) * 3600`（UTC 整点）；日桶 `day_ts` 取本地日历日当天 0 点（`QDate::startOfDay()`）。

## 4. 清理（防止无限增长）

`MaintenanceService` 每隔 `retention.checkIntervalSec`（默认 3600 秒）检查一次：

| 清理对象 | 依据 | 默认保留 |
|---|---|---|
| `vital_record` | 设备时间 `ts` | `retention.rawDays` = 90 天 |
| `vital_reject` | 服务端时间 `received_at` | `retention.rejectDays` = 30 天 |

- 用 `DELETE ... ORDER BY ... LIMIT 5000` 分批删除（一轮最多 50 批），避免一次删太多锁表太久
- `vital_hourly`、`vital_daily`、`device_baseline`、`alert_event` **不清理**（量小）
- 每次删了东西会打日志：`[清理] 已删除 90 天前的原始记录 N 条`

对应 `backend/config.json`：

```json
"retention": {
  "enabled": true,
  "rawDays": 90,
  "rejectDays": 30,
  "checkIntervalSec": 3600
}
```

## 5. 为什么不换成 InfluxDB / TDengine 这类时序数据库

时序库的优势在几十亿个点、高频采集（毫秒级）的工业场景。毕设这个量级（单设备一年最多千万行，且已有三层结构+清理）MySQL 完全够用；换库还会把前面所有 SQL、接口、部署都推倒重来。将来真到了那个量级，`DatabaseManager` 已经把存储访问收在一层里，换实现不用动上层。

## 6. 如果以后设备变多或采样更快（可选增强）

- **按月分区**：`vital_record` 按 `ts` 做 RANGE 分区，清理改成 `DROP PARTITION`（比 DELETE 快，不产生碎片）
- **批量写入**：每秒多次采样时，把每条一次事务改成“攒 N 条 / 每 1 秒提交一次”的批量 INSERT
- **归档**：清理前把过期原始数据导出成 CSV/Parquet 留档

## 7. 新增的查询接口

`GET /api/vital/hourly?device=device001&hours=24`（hours 最大 2160）——返回小时汇总（long 格式）：

```json
{
  "device": "device001", "hours": 24, "from": 1766515200, "to": 1766601600, "count": 4,
  "records": [
    {"bucketTs": 1766599200, "bucketText": "2026-12-25 18:00", "metric": "spo2",
     "sampleCount": 60, "avg": 96.5, "min": 95, "max": 98}
  ]
}
```

看板画长时间段曲线时用这个接口，不用拉几万条原始行。

`GET /api/vital/daily?device=device001&days=30`（days 默认 30，最大 3650，v0.4）——日级汇总，字段同小时接口，只是 `bucketTs/bucketText` 换成 `dayTs/dayText`：

```json
{
  "device": "device001", "days": 30, "from": 1763993600, "to": 1766585600, "count": 4,
  "records": [
    {"dayTs": 1766592000, "dayText": "2026-12-25", "metric": "spo2",
     "sampleCount": 864, "avg": 96.8, "min": 88, "max": 99}
  ]
}
```
