-- =============================================================
-- vital-cloud 数据库升级脚本 v0.2 → v0.3（数据量治理：小时汇总表）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/upgrade_v0.3.sql
-- 说明：可重复执行。
--   * 新建 vital_hourly（每设备每小时每指标一行：avg / min / max / count）
--   * 把已有的 vital_record 回填进小时汇总（按整点桶聚合）——老数据不用重发
--   * 不动 vital_record / alert_event / device_baseline 的已有行
-- =============================================================

USE vital_cloud;

CREATE TABLE IF NOT EXISTS vital_hourly (
  device_id    VARCHAR(32) NOT NULL,
  bucket_ts    BIGINT      NOT NULL COMMENT '小时桶起点（Unix 秒，整点）',
  metric       VARCHAR(8)  NOT NULL COMMENT 'hr / spo2 / resp / temp',
  sample_count INT         NOT NULL DEFAULT 0 COMMENT '该小时该指标的原始样本数',
  avg_value    DOUBLE      NULL     COMMENT '该小时均值',
  min_value    DOUBLE      NULL,
  max_value    DOUBLE      NULL,
  updated_at   DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3),
  PRIMARY KEY (device_id, bucket_ts, metric),
  KEY idx_bucket_ts (bucket_ts)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='生理指标小时汇总（增量汇总 + 数据量治理）';

-- ---------- 回填：把已有原始记录按小时桶聚合进 vital_hourly ----------
-- 每个指标一条 INSERT…SELECT；ON DUPLICATE KEY UPDATE 保证重复执行结果不变。
INSERT INTO vital_hourly (device_id, bucket_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, (ts DIV 3600) * 3600, 'hr', COUNT(hr), AVG(hr), MIN(hr), MAX(hr)
FROM vital_record WHERE hr IS NOT NULL
GROUP BY device_id, (ts DIV 3600) * 3600
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);

INSERT INTO vital_hourly (device_id, bucket_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, (ts DIV 3600) * 3600, 'spo2', COUNT(spo2), AVG(spo2), MIN(spo2), MAX(spo2)
FROM vital_record WHERE spo2 IS NOT NULL
GROUP BY device_id, (ts DIV 3600) * 3600
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);

INSERT INTO vital_hourly (device_id, bucket_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, (ts DIV 3600) * 3600, 'resp', COUNT(resp), AVG(resp), MIN(resp), MAX(resp)
FROM vital_record WHERE resp IS NOT NULL
GROUP BY device_id, (ts DIV 3600) * 3600
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);

INSERT INTO vital_hourly (device_id, bucket_ts, metric, sample_count, avg_value, min_value, max_value)
SELECT device_id, (ts DIV 3600) * 3600, 'temp', COUNT(temp), AVG(temp), MIN(temp), MAX(temp)
FROM vital_record WHERE temp IS NOT NULL
GROUP BY device_id, (ts DIV 3600) * 3600
ON DUPLICATE KEY UPDATE
  sample_count = VALUES(sample_count), avg_value = VALUES(avg_value),
  min_value = VALUES(min_value), max_value = VALUES(max_value);
