-- =============================================================
-- vital-cloud 数据库升级脚本 v0.8 → v0.9（云端指令服务 / 设备硬件状态）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/upgrade_v0.9.sql
-- 说明：可重复执行（先查 information_schema，列/表已存在就跳过）
--   * 新建 device_command 表：云端下发的控制指令与设备回执
--   * device 表加 hw_state / hw_state_ts / hw_state_at 三列：
--     设备通过独立主题 vital/{deviceId}/quality 上报的硬件状态
--     （ok / finger_off / sensor_fault）
-- =============================================================

USE vital_cloud;

CREATE TABLE IF NOT EXISTS device_command (
  cmd_id      VARCHAR(64)  NOT NULL COMMENT '指令编号（下发报文和回执都带它）',
  device_id   VARCHAR(32)  NOT NULL COMMENT '目标设备',
  type        VARCHAR(24)  NOT NULL COMMENT '指令类型：set_interval / report_now / ping',
  params      VARCHAR(255) NULL     COMMENT '指令参数 JSON 文本，例如 {"interval":30}',
  status      VARCHAR(16)  NOT NULL COMMENT 'sent=已下发等回执 / acked=设备已确认 / failed=设备拒绝或执行失败 / timeout=超时未回执',
  issued_at   DATETIME(3)  NOT NULL DEFAULT CURRENT_TIMESTAMP(3) COMMENT '云端受理时间',
  sent_at     DATETIME(3)  NULL     COMMENT '发布到 cmd/{id}/req 的时间',
  acked_at    DATETIME(3)  NULL     COMMENT '收到设备回执的时间',
  result      VARCHAR(255) NULL     COMMENT '回执说明（设备 detail）或超时说明',
  PRIMARY KEY (cmd_id),
  KEY idx_device_issued (device_id, issued_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='云端下发的控制指令记录';

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device' AND COLUMN_NAME = 'hw_state');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device ADD COLUMN hw_state VARCHAR(16) NULL COMMENT ''v0.9 设备硬件状态（来自 vital/{id}/quality）：ok / finger_off / sensor_fault；NULL=从未上报'' AFTER status_updated_at',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device' AND COLUMN_NAME = 'hw_state_ts');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device ADD COLUMN hw_state_ts BIGINT NULL COMMENT ''v0.9 硬件状态里带的设备时间（Unix 秒）'' AFTER hw_state',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;

SET @col_exists := (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'device' AND COLUMN_NAME = 'hw_state_at');
SET @ddl := IF(@col_exists = 0,
  'ALTER TABLE device ADD COLUMN hw_state_at DATETIME(3) NULL COMMENT ''v0.9 云端收到硬件状态的时间'' AFTER hw_state_ts',
  'DO 0');
PREPARE stmt FROM @ddl; EXECUTE stmt; DEALLOCATE PREPARE stmt;
