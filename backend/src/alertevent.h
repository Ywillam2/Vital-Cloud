#pragma once

#include <QString>

// 一次预警事件（对应 alert_event 一行）
struct AlertEvent {
    qint64 id = 0;             // alert_event.id（入库后回填）
    QString deviceId;
    qint64 ts = 0;             // 触发时刻（设备时间，Unix 秒）
    QString alertType;         // spo2_low / hr_high / temp_low ...
    QString metric;            // hr / spo2 / resp / temp
    int direction = 0;         // -1 = 低于下限，+1 = 高于上限
    int level = 1;             // 1 提示 / 2 警告 / 3 严重
    double value = 0.0;        // 实测值
    double threshold = 0.0;    // 被突破的阈值（下限或上限）
    double baselineCenter = 0.0;
    double baselineSpread = 0.0;
    bool personalized = false; // true=按个人动态阈值判定；false=按人群通用阈值判定
    int consecutiveCount = 0;  // 连续越界次数
    QString message;           // 可读的预警解释
    bool acknowledged = false;
    qint64 createdAt = 0;      // 服务端入库时间（Unix 秒）

    // —— v0.7 联合判定（旧版逐指标路径：triggerRule 为空、其余为 0）——
    QString triggerRule;       // single / joint / volatility（同时命中用 + 连接，如 "single+joint"）
    double riskScore = 0.0;    // 多参数联合风险 R_k
    double zScore = 0.0;       // 主指标（触发时 Z 最大的指标）的单侧 Z
    double volRatio = 0.0;     // 主指标的波动度放大比 V_k
};

QString metricDisplayName(const QString &metric);   // hr → 心率
QString metricUnit(const QString &metric);          // hr → bpm
QString alertLevelText(int level);                  // 1 → 提示
QString formatMetricValue(const QString &metric, double value);   // 体温保留 1 位小数，其余取整
