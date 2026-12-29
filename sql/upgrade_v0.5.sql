-- =============================================================
-- vital-cloud 数据库升级脚本 v0.4 → v0.5（设备在线状态 / LWT）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/upgrade_v0.5.sql
-- 说明：给 device 表加 online、status_updated_at 两列；可重复执行
--      （先查 information_schema，列已存在就跳过 ALTER）
-- =============================================================

USE vital_cloud;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device' AND COLUMN_NAME = 'online');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device ADD COLUMN online TINYINT(1) NULL COMMENT ''设备在线状态（由 MQTT 状态主题 vital/{id}/status 维护；NULL=从未上报）'' AFTER last_seen_at',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device' AND COLUMN_NAME = 'status_updated_at');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device ADD COLUMN status_updated_at DATETIME NULL COMMENT ''最近一次状态上报（online/offline）时间'' AFTER online',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;
