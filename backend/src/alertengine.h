#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include "alertevent.h"
#include "appconfig.h"

class BaselineService;
class DatabaseManager;
struct Baseline;
struct VitalRecord;

// 预警引擎：
//   · risk.enabled = false（v0.4 行为，默认）：每条入库记录逐指标与动态阈值比较；
//       连续 persistCount 次同向越界才报；分级（危急值→3 / 越界≥1 波动度→2 / 否则 1）；
//       同指标同方向冷却；命中写 alert_event 并发出 alertRaised 信号。
//   · risk.enabled = true（v0.7 联合判定，对应《数学公式.md》§5）：
//       静息门控（activity 为活动段 → 不判定）
//       → 每个指标算方向感知单侧 Z（SpO2 取低侧，HR/Resp/Temp 取高侧）与波动度比 V_k
//       → A_k = ① 单指标 Z>kSingle 或绝对红线  |  ② 联合风险 R_k>kJoint  |  ③ V_k>gammaV 且 Z>kMild
//       → L-of-Q 门控（最近 gateQ 个有效样本里 ≥gateL 个异常）
//       → 设备级冷却 → 写 alert_event（带 trigger_rule / risk_score / z_score / vol_ratio）并 alertRaised。
class AlertEngine : public QObject
{
    Q_OBJECT
public:
    AlertEngine(DatabaseManager *database, BaselineService *baselines, const AlertConfig &config,
                QObject *parent = nullptr);

public slots:
    void evaluate(const VitalRecord &record);

signals:
    void alertRaised(const AlertEvent &event);

private:
    struct Streak {
        int direction = 0;
        int consecutive = 0;
    };
    struct RememberedAlert {
        bool exists = false;
        qint64 ts = 0;
        int level = 0;
        int direction = 0;
    };

    void evaluateMetric(const VitalRecord &record, const QString &metric, double value);   // 旧版逐指标
    void evaluateRisk(const VitalRecord &record);                                          // v0.7 联合判定
    QString buildMessage(const QString &metric, double value, const Baseline &baseline,
                         int direction, int consecutive) const;                            // 旧版文案

    DatabaseManager *m_database = nullptr;
    BaselineService *m_baselines = nullptr;
    AlertConfig m_config;
    QHash<QString, Streak> m_streaks;                     // 旧版：deviceId|metric → 连续越界
    QHash<QString, RememberedAlert> m_lastAlerts;         // 旧版：deviceId|metric → 冷却记忆
    QHash<QString, QVector<int>> m_gateWindows;           // v0.7：deviceId → 最近 gateQ 个 A_k（1/0）
    QHash<QString, RememberedAlert> m_lastDeviceAlerts;   // v0.7：deviceId → 设备级冷却记忆
};
