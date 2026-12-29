-- =============================================================
-- vital-cloud 数据库升级脚本 v0.3 → v0.4（对齐开题报告：日级汇总）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/upgrade_v0.4.sql
-- 说明：可重复执行。
--   * 新建 vital_daily（每设备 × 每天 × 每指标一行：avg / min / max / count）
--   * 把已有的 vital_record 按“本地日历日”回填进去（UNIX_TIMESTAMP(DATE(...)) 取当天 0 点）
--   * 不动其他表的已有行
-- =============================================================

USE vital_cloud;

CREATE TABLE IF NOT EXISTS vital_daily (
  device_id    VARCHAR(32) NOT NULL,
  day_ts       BIGINT      NOT NULL COMMENT '日桶起点（本地时间 0 点，Unix 秒）',
  metric       VARCHAR(8)  NOT NULL COMMENT 'hr / spo2 / resp / temp',
  sample_count INT         NOT NULL DEFAULT 0 COMMENT '当天该指标的原始样本数',
  avg_value    DOUBLE      NULL     COMMENT '当天均值',
  min_value    DOUBLE      NULL,
  max_value    DOUBLE      NULL,
  updated_at   DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3),
  PRIMARY KEY (device_id, day_ts, metric),
  KEY idx_day_ts (day_ts)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='生理指标日级汇总';

-- ---------- 回填：把已有原始记录按本地日期聚合进 vital_daily ----------
INSERT INTO vital_daily (device_id, day_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, UNIX_TIMESTAMP(DATE(FROM_UNIXTIME(ts))) AS day_ts, 'hr', COUNT(hr), AVG(hr), MIN(hr), MAX(hr)
FROM vital_record WHERE hr IS NOT NULL
GROUP BY device_id, day_ts
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);

INSERT INTO vital_daily (device_id, day_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, UNIX_TIMESTAMP(DATE(FROM_UNIXTIME(ts))) AS day_ts, 'spo2', COUNT(spo2), AVG(spo2), MIN(spo2), MAX(spo2)
FROM vital_record WHERE spo2 IS NOT NULL
GROUP BY device_id, day_ts
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);

INSERT INTO vital_daily (device_id, day_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, UNIX_TIMESTAMP(DATE(FROM_UNIXTIME(ts))) AS day_ts, 'resp', COUNT(resp), AVG(resp), MIN(resp), MAX(resp)
FROM vital_record WHERE resp IS NOT NULL
GROUP BY device_id, day_ts
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);

INSERT INTO vital_daily (device_id, day_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, UNIX_TIMESTAMP(DATE(FROM_UNIXTIME(ts))) AS day_ts, 'temp', COUNT(temp), AVG(temp), MIN(temp), MAX(temp)
FROM vital_record WHERE temp IS NOT NULL
GROUP BY device_id, day_ts
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);
