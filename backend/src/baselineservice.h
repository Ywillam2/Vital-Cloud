#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include "appconfig.h"
#include "baseline.h"

class DatabaseManager;

// 定时分析：周期性地为每台设备、每个指标重算个体化基线，写入 device_baseline 并缓存在内存里。
// 阈值公式：中心（中位数） ± kSigma × 波动度（1.4826 × MAD，带下限）；
// 样本数不足 minSamples 时 personalized=false，阈值退回人群通用参考值。
class BaselineService : public QObject
{
    Q_OBJECT
public:
    BaselineService(DatabaseManager *database, const AlertConfig &config, QObject *parent = nullptr);

    void start();   // 立即算一次，然后按 analysisIntervalSec 周期刷新
    void stop();

    // 取当前基线；内存里没有该设备该指标的缓存时返回 false
    bool baselineFor(const QString &deviceId, const QString &metric, Baseline &out) const;

    // 纯计算，不做 IO，方便单测
    static Baseline computeBaseline(const QString &deviceId, const QString &metric,
                                    QVector<double> values, qint64 windowStartTs, qint64 windowEndTs,
                                    const AlertConfig &config);

public slots:
    void refreshNow();

private:
    DatabaseManager *m_database = nullptr;
    AlertConfig m_config;
    QTimer m_timer;
    QHash<QString, QHash<QString, Baseline>> m_cache;   // deviceId → metric → baseline
};
