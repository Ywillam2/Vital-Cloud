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

    // v0.7：波动度放大比 V_k（由原始样本 ts + values 计算，按时间升序）。
    //   每小时算一个标准差 sigma_h（样本数 < 20 的小时跳过；下限 sigmaMin）；
    //   sigma_short = sqrt(mean(sigma_h^2, 最近 shortHours 小时))，sigma_long 同理（长窗 longHours）；
    //   V_k = sigma_short / sigma_long；样本不足（短窗 < 6 小时 / 长窗 < 48 小时）时 V = 1（中性）。
    //   注：《数学公式.md》§4 写的是"原始样本 MAD 短/长窗之比"；SpO2 是 1% 整数分辨率时
    //   MAD 会在 0.5/1.0 之间量化跳变，所以这里按小时先求标准差再聚合（见 docs/experiment-report.md）。
    static void computeVolatility(const QVector<qint64> &stamps, const QVector<double> &values,
                                  qint64 nowTs, int shortHours, int longHours, double sigmaMin,
                                  double &volShort, double &volLong, double &volRatio);

    // 回放/测试用：把算好的基线直接放进内存缓存（正常流程由 refreshNow() 写入）
    void rememberBaseline(const Baseline &baseline);

public slots:
    void refreshNow();

private:
    DatabaseManager *m_database = nullptr;
    AlertConfig m_config;
    QTimer m_timer;
    QHash<QString, QHash<QString, Baseline>> m_cache;   // deviceId → metric → baseline
};
