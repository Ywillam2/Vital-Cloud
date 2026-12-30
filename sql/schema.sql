-- =============================================================
-- vital-cloud 数据库初始化脚本（MySQL 8.x）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/schema.sql
-- 说明：只新建不存在的库和表，可重复执行，不会删除已有数据
-- =============================================================

CREATE DATABASE IF NOT EXISTS vital_cloud
  DEFAULT CHARACTER SET utf8mb4
  DEFAULT COLLATE utf8mb4_unicode_ci;

USE vital_cloud;

-- 设备表：每台监测设备一行；数据到达时由后端自动登记
CREATE TABLE IF NOT EXISTS device (
  device_id     VARCHAR(32)  NOT NULL COMMENT '设备编号，对应 MQTT 主题里的 {deviceId}',
  display_name  VARCHAR(64)  NULL     COMMENT '备注名，例如“家里的那台”',
  last_seen_ts  BIGINT       NULL     COMMENT '最近一条数据的设备时间（Unix 秒）',
  last_seen_at  DATETIME     NULL     COMMENT '服务端最近一次收到该设备数据的时间',
  online            TINYINT(1)  NULL  COMMENT '设备在线状态（由 MQTT 状态主题 vital/{id}/status 维护；NULL=设备从未上报过状态）',
  status_updated_at DATETIME    NULL  COMMENT '最近一次状态上报（online/offline）时间',
  hw_state          VARCHAR(16) NULL  COMMENT 'v0.9 设备硬件状态（来自 vital/{id}/quality）：ok / finger_off / sensor_fault；NULL=从未上报',
  hw_state_ts       BIGINT      NULL  COMMENT 'v0.9 硬件状态里带的设备时间（Unix 秒）',
  hw_state_at       DATETIME(3) NULL  COMMENT 'v0.9 云端收到硬件状态的时间',
  created_at    DATETIME     NOT NULL DEFAULT CURRENT_TIMESTAMP COMMENT '首次登记时间',
  PRIMARY KEY (device_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='监测设备';

-- 生理指标时序表：一行 = 一条通过校验的上报报文
CREATE TABLE IF NOT EXISTS vital_record (
  id          BIGINT UNSIGNED  NOT NULL AUTO_INCREMENT,
  device_id   VARCHAR(32)      NOT NULL COMMENT '设备编号',
  ts          BIGINT           NOT NULL COMMENT '设备时间（Unix 秒）',
  hr          SMALLINT         NULL     COMMENT '心率 bpm',
  spo2        TINYINT UNSIGNED NULL     COMMENT '血氧饱和度 %',
  resp        TINYINT UNSIGNED NULL     COMMENT '呼吸率 次/分',
  temp        DECIMAL(4,1)     NULL     COMMENT '体温 ℃',
  activity    VARCHAR(16)      NULL     COMMENT '活动状态：still / walk / rest 等',
  battery     TINYINT UNSIGNED NULL     COMMENT '设备电量 %',
  raw_json    TEXT             NULL     COMMENT '原始报文，便于日后重新清洗与追溯',
  received_at DATETIME(3)      NOT NULL DEFAULT CURRENT_TIMESTAMP(3) COMMENT '服务端入库时间',
  PRIMARY KEY (id),
  UNIQUE KEY uk_device_ts (device_id, ts),
  KEY idx_ts (ts)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='生理指标时序数据';

-- 小时汇总表（v0.3 数据量治理）：每设备 × 每小时 × 每指标一行；入库时实时增量维护（avg/min/max/count）。
-- 15 天的个体化基线就从这个表算（15 天 = 360 个桶），不用每次去扫几百万条原始记录。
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

-- 日级汇总表（v0.4）：每设备 × 每天 × 每指标一行（日桶按本地日历日，day_ts = 当天 0 点的 Unix 秒）。
-- 用于“按日”长周期趋势查询（周/月/年），入库时增量维护。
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

-- 拒收表：解析失败或范围校验不通过的数据留底，用于排查设备问题和统计数据质量
CREATE TABLE IF NOT EXISTS vital_reject (
  id          BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
  device_id   VARCHAR(32)     NULL,
  topic       VARCHAR(128)    NULL     COMMENT '原始 MQTT 主题',
  payload     TEXT            NULL     COMMENT '原始报文（最多保留 4000 字符）',
  reason      VARCHAR(255)    NOT NULL COMMENT '拒收原因',
  received_at DATETIME(3)     NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
  PRIMARY KEY (id),
  KEY idx_received_at (received_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='被拒收的报文';

-- 个体化基线表（v0.2）：每设备每指标一行，由“定时分析”周期刷新。
--   center/spread = 近窗口样本的中位数 / 波动度（1.4826 × MAD，带下限）
--   low_limit/high_limit = 动态阈值上下限（personalized=1 时由 center ± k×spread 得来；
--                          personalized=0 表示样本还不够，阈值退回人群通用参考值）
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
  vol_short      DOUBLE      NULL     COMMENT 'v0.7 V_k 短窗波动度（最近 vShortHours 小时每小时标准差的均方根）',
  vol_long       DOUBLE      NULL     COMMENT 'v0.7 V_k 长窗波动度（vLongHours 小时）',
  vol_ratio      DOUBLE      NULL     DEFAULT 1 COMMENT 'v0.7 波动度放大比 V_k = vol_short / vol_long（1=中性/样本不足）',
  updated_at     DATETIME(3)  NOT NULL DEFAULT CURRENT_TIMESTAMP(3) ON UPDATE CURRENT_TIMESTAMP(3),
  PRIMARY KEY (device_id, metric)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='个体化动态基线（定时分析产出）';

-- 预警事件表（v0.2 起由预警引擎写入）
CREATE TABLE IF NOT EXISTS alert_event (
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
  trigger_rule      VARCHAR(24)     NULL     COMMENT 'v0.7 触发规则：single / joint / volatility（同时命中用 + 连接）；NULL=旧版逐指标判定',
  risk_score        DOUBLE          NULL     COMMENT 'v0.7 多参数联合风险 R_k',
  z_score           DOUBLE          NULL     COMMENT 'v0.7 主指标（触发时 Z 最大）的单侧 Z',
  vol_ratio         DOUBLE          NULL     COMMENT 'v0.7 主指标的波动度放大比 V_k',
  acknowledged      TINYINT(1)      NOT NULL DEFAULT 0 COMMENT '是否已被用户确认',
  acknowledged_at   DATETIME(3)     NULL     COMMENT '确认时间',
  created_at        DATETIME(3)     NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
  PRIMARY KEY (id),
  KEY idx_device_ts (device_id, ts),
  KEY idx_created_at (created_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='预警事件';

-- 控制指令表（v0.9）：云端下发的指令（cmd/{deviceId}/req）与设备回执（cmd/{deviceId}/ack）都记在这里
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
