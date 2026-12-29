#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include "alertevent.h"
#include "appconfig.h"

class BaselineService;
class DatabaseManager;
struct Baseline;
struct VitalRecord;

// 预警引擎：每条入库记录逐指标与其动态阈值比较。
//   1) 连续 persistCount 次越界才算真预警（单次波动/伪迹不报）；
//   2) 分级：危急值 → 3 级；越界幅度 ≥ 1 个波动度 → 2 级；否则 1 级；
//   3) 冷却：同方向、冷却期内且级别没升 → 不重复报；
//   4) 命中后写 alert_event 并发出 alertRaised 信号（由 AlertNotifier 发到 MQTT）。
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
        int direction = 0;     // 当前连续越界方向：-1 / +1 / 0
        int consecutive = 0;   // 连续越界次数
    };
    struct RememberedAlert {
        bool exists = false;
        qint64 ts = 0;
        int level = 0;
        int direction = 0;
    };

    void evaluateMetric(const VitalRecord &record, const QString &metric, double value);
    QString buildMessage(const QString &metric, double value, const Baseline &baseline,
                         int direction, int consecutive) const;

    DatabaseManager *m_database = nullptr;
    BaselineService *m_baselines = nullptr;
    AlertConfig m_config;
    QHash<QString, Streak> m_streaks;              // key: deviceId|metric
    QHash<QString, RememberedAlert> m_lastAlerts;  // key: deviceId|metric
};
