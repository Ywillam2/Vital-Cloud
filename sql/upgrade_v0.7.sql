-- =============================================================
-- vital-cloud 数据库升级脚本 v0.6 → v0.7（联合判定：V_k / R_k / 触发规则）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/upgrade_v0.7.sql
-- 说明：可重复执行（先查 information_schema，列已存在就跳过 ALTER）
--   * device_baseline 加 vol_short / vol_long / vol_ratio（V_k 波动度放大比）
--   * alert_event 加 trigger_rule / risk_score / z_score / vol_ratio
--     （旧版逐指标判定写入的事件这四列为 NULL，看板/接口照常能读）
-- =============================================================

USE vital_cloud;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device_baseline' AND COLUMN_NAME = 'vol_short');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device_baseline ADD COLUMN vol_short DOUBLE NULL COMMENT ''V_k 短窗波动度（最近 vShortHours 小时每小时标准差的均方根）'' AFTER window_end_ts',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device_baseline' AND COLUMN_NAME = 'vol_long');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device_baseline ADD COLUMN vol_long DOUBLE NULL COMMENT ''V_k 长窗波动度（vLongHours 小时）'' AFTER vol_short',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device_baseline' AND COLUMN_NAME = 'vol_ratio');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device_baseline ADD COLUMN vol_ratio DOUBLE NULL DEFAULT 1 COMMENT ''波动度放大比 V_k = vol_short / vol_long（1=中性/样本不足）'' AFTER vol_long',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'alert_event' AND COLUMN_NAME = 'trigger_rule');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE alert_event ADD COLUMN trigger_rule VARCHAR(24) NULL COMMENT ''v0.7 触发规则：single / joint / volatility（同时命中用 + 连接）；NULL=旧版逐指标判定'' AFTER message',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'alert_event' AND COLUMN_NAME = 'risk_score');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE alert_event ADD COLUMN risk_score DOUBLE NULL COMMENT ''v0.7 多参数联合风险 R_k'' AFTER trigger_rule',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'alert_event' AND COLUMN_NAME = 'z_score');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE alert_event ADD COLUMN z_score DOUBLE NULL COMMENT ''v0.7 主指标（触发时 Z 最大）的单侧 Z'' AFTER risk_score',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'alert_event' AND COLUMN_NAME = 'vol_ratio');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE alert_event ADD COLUMN vol_ratio DOUBLE NULL COMMENT ''v0.7 主指标的波动度放大比 V_k'' AFTER z_score',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;
