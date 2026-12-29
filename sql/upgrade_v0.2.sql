-- =============================================================
-- vital-cloud 数据库升级脚本 v0.1 → v0.2（加入个体化基线与预警引擎）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/upgrade_v0.2.sql
-- 说明：可重复执行。
--   * device_baseline 是新建表，用 CREATE TABLE IF NOT EXISTS，不动已有数据；
--   * alert_event 在 v0.1 里只是“预留表”、从未写入过数据，这里直接删掉按 v0.2 结构重建。
-- =============================================================

USE vital_cloud;

CREATE TABLE IF NOT EXISTS device_baseline (
  device_id      VARCHAR(32)  NOT NULL,
  metric         VARCHAR(8)   NOT NULL COMMENT '指标：hr / spo2 / resp / temp',
  sample_count   INT          NOT NULL DEFAULT 0 COMMENT '参与计算的样本数',
  center         DOUBLE       NULL     COMMENT '个人基线中心（中位数）',
  spread         DOUBLE       NULL     COMMENT '个体波动度（1.4826×MAD，不低于配置下限）',
  low_limit      DOUBLE       NULL     COMMENT '动态阈值下限',
  high_limit     DOUBLE       NULL     COMMENT '动态阈值上限',
  personalized   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT '1=样本已足够，启用个体化阈值；0=基线建立中',
  window_start_ts BIGINT      NULL     COMMENT '参与计算的样本最早 ts',
  window_end_ts   BIGINT      NULL     COMMENT '参与计算的样本最晚 ts',
  updated_at     DATETIME(3)  NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3),
  PRIMARY KEY (device_id, metric)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='个体化动态基线（定时分析产出）';

DROP TABLE IF EXISTS alert_event;

CREATE TABLE alert_event (
  id                BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
  device_id         VARCHAR(32)     NOT NULL,
  ts                BIGINT          NOT NULL COMMENT '触发时刻（设备时间，Unix 秒）',
  alert_type        VARCHAR(32)     NOT NULL COMMENT '预警类型：spo2_low / hr_high / hr_low / resp_low / resp_high / temp_high / temp_low',
  metric            VARCHAR(8)      NOT NULL COMMENT '指标：hr / spo2 / resp / temp',
  direction         TINYINT         NOT NULL COMMENT '-1=低于下限 +1=高于上限',
  level             TINYINT         NOT NULL DEFAULT 1 COMMENT '1=提示 2=警告 3=严重',
  value             DOUBLE          NOT NULL COMMENT '触发时的实测值',
  threshold         DOUBLE          NOT NULL COMMENT '被突破的阈值（上限或下限）',
  baseline_center   DOUBLE          NULL     COMMENT '当时的基线中心',
  baseline_spread   DOUBLE          NULL     COMMENT '当时的波动度',
  personalized      TINYINT(1)      NOT NULL DEFAULT 0 COMMENT '1=按个人动态阈值判定 0=按人群通用阈值判定',
  consecutive_count INT             NOT NULL DEFAULT 1 COMMENT '连续越界次数',
  message           VARCHAR(255)    NULL     COMMENT '可读的预警解释',
  acknowledged      TINYINT(1)      NOT NULL DEFAULT 0 COMMENT '是否已被用户确认',
  acknowledged_at   DATETIME(3)     NULL     COMMENT '确认时间',
  created_at        DATETIME(3)     NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
  PRIMARY KEY (id),
  KEY idx_device_ts (device_id, ts),
  KEY idx_created_at (created_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='预警事件';
