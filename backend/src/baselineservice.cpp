#include "baselineservice.h"

#include <QDateTime>
#include <QDebug>
#include <QStringList>

#include <algorithm>
#include <cmath>

#include "alertevent.h"
#include "databasemanager.h"

namespace {

const QStringList &allMetrics()
{
    static const QStringList list = {
        QStringLiteral("hr"), QStringLiteral("spo2"), QStringLiteral("resp"), QStringLiteral("temp"),
    };
    return list;
}

double medianOfSorted(const QVector<double> &sorted)
{
    const qsizetype n = sorted.size();
    if (n == 0)
        return 0.0;
    if (n % 2 == 1)
        return sorted.at(n / 2);
    return (sorted.at(n / 2 - 1) + sorted.at(n / 2)) / 2.0;
}

// 各指标的生理硬边界（与报文校验规则一致），动态阈值不能越出这个范围
struct HardLimits { double lo; double hi; };

HardLimits hardLimitsFor(const QString &metric)
{
    if (metric == QLatin1String("hr"))   return {20.0, 250.0};
    if (metric == QLatin1String("spo2")) return {50.0, 100.0};
    if (metric == QLatin1String("resp")) return {4.0, 60.0};
    return {30.0, 43.0};   // temp
}

} // namespace

BaselineService::BaselineService(DatabaseManager *database, const AlertConfig &config, QObject *parent)
    : QObject(parent), m_database(database), m_config(config)
{
    m_timer.setInterval(m_config.analysisIntervalSec * 1000);
    connect(&m_timer, &QTimer::timeout, this, &BaselineService::refreshNow);
}

void BaselineService::start()
{
    refreshNow();       // 启动时先算一次，把上次运行留下的数据利用起来
    m_timer.start();
}

void BaselineService::stop()
{
    m_timer.stop();
}

Baseline BaselineService::computeBaseline(const QString &deviceId, const QString &metric,
                                          QVector<double> values, qint64 windowStartTs, qint64 windowEndTs,
                                          const AlertConfig &config)
{
    Baseline b;
    b.deviceId = deviceId;
    b.metric = metric;
    b.sampleCount = static_cast<int>(values.size());
    b.windowStartTs = windowStartTs;
    b.windowEndTs = windowEndTs;
    b.valid = true;

    // 人群先验：把通用阈值区间 [low, high] 等价成“人群中心 ± kSigma × 人群波动度”，
    // 这样冷启动阶段才能和个体基线按权重线性混合
    const MetricRange population = config.populationFor(metric);
    const double popCenter = (population.low + population.high) / 2.0;
    const double popSpread = qMax(0.0, (population.high - population.low) / (2.0 * config.kSigma));

    if (values.isEmpty()) {
        // 一条样本都没有：权重 0，阈值就是人群通用参考范围
        b.center = popCenter;
        b.spread = popSpread;
        b.lowLimit = population.low;
        b.highLimit = population.high;
        b.weight = 0.0;
        b.personalized = false;
        return b;
    }

    // ① 基线中心：指数加权移动平均 EWMA（values 按时间正序传入）
    //    alpha 可在 config 里指定；不指定就用 α = 2/(n+1)（等效于“跨度为 n 的窗”）
    const double alpha = config.ewmaAlpha > 0.0
                             ? config.ewmaAlpha
                             : 2.0 / (static_cast<double>(values.size()) + 1.0);
    double ewma = values.first();
    for (qsizetype i = 1; i < values.size(); ++i)
        ewma = alpha * values.at(i) + (1.0 - alpha) * ewma;

    // ② 波动度：MAD（中位绝对偏差，对中位数）× 1.4826 还原成近似标准差，再加下限防止阈值过窄
    QVector<double> sorted = values;
    std::sort(sorted.begin(), sorted.end());
    const double median = medianOfSorted(sorted);
    QVector<double> deviations;
    deviations.reserve(sorted.size());
    for (const double v : sorted)
        deviations.append(std::abs(v - median));
    std::sort(deviations.begin(), deviations.end());
    double spreadIndividual = 1.4826 * medianOfSorted(deviations);
    const double minSpread = config.minSpreadFor(metric);
    if (spreadIndividual < minSpread)
        spreadIndividual = minSpread;

    // ③ 冷启动加权迁移：w = min(1, 样本数 / minSamples)，从人群先验平滑过渡到个人基线
    //    （开题报告：探索由人群先验向个体阈值平滑迁移的加权策略）
    const double weight = qBound(0.0, static_cast<double>(b.sampleCount) /
                                          static_cast<double>(config.minSamples), 1.0);
    b.weight = weight;
    b.center = weight * ewma + (1.0 - weight) * popCenter;
    b.spread = weight * spreadIndividual + (1.0 - weight) * popSpread;
    b.personalized = (b.sampleCount >= config.minSamples);

    const HardLimits hard = hardLimitsFor(metric);
    b.lowLimit = qMax(hard.lo, b.center - config.kSigma * b.spread);
    b.highLimit = qMin(hard.hi, b.center + config.kSigma * b.spread);
    return b;
}

void BaselineService::refreshNow()
{
    QString error;
    QStringList deviceIds;
    if (!m_database->queryDeviceIds(deviceIds, &error)) {
        qWarning().noquote() << QStringLiteral("[分析] 读取设备列表失败：%1").arg(error);
        return;
    }
    if (deviceIds.isEmpty())
        return;   // 还没有任何设备，不用算也不用刷屏

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 fromTs = now - static_cast<qint64>(m_config.windowHours) * 3600;
    int personalizedCount = 0;

    for (const QString &deviceId : deviceIds) {
        for (const QString &metric : allMetrics()) {
            // 优先用“小时汇总”算基线：15 天窗口 = 最多 360 个桶，与采样频率无关，查询也很轻。
            // 小时桶还不够（新设备刚上线）时退回原始样本（最近 maxSamples 条）——保证刚装就能用上个体化阈值。
            QVector<double> samples;
            qint64 minTs = 0;
            qint64 maxTs = 0;
            bool fromHourly = false;

            QVector<double> hourlySamples;
            qint64 hourlyMin = 0;
            qint64 hourlyMax = 0;
            if (m_database->queryHourlySamples(deviceId, metric, fromTs, hourlySamples,
                                               hourlyMin, hourlyMax, &error)
                && hourlySamples.size() >= m_config.minSamples) {
                samples = hourlySamples;
                minTs = hourlyMin;
                maxTs = hourlyMax;
                fromHourly = true;
            } else if (!m_database->queryMetricSamples(deviceId, metric, fromTs, m_config.maxSamples,
                                                       samples, minTs, maxTs, &error)) {
                qWarning().noquote() << QStringLiteral("[分析] 读取样本失败（%1 / %2）：%3")
                                            .arg(deviceId, metric, error);
                continue;
            }

            const Baseline baseline =
                computeBaseline(deviceId, metric, samples, minTs, maxTs, m_config);

            const QHash<QString, Baseline> previous = m_cache.value(deviceId);
            const bool hadPrevious = previous.contains(metric);
            const Baseline old = previous.value(metric);

            if (!m_database->upsertBaseline(baseline, &error)) {
                qWarning().noquote() << QStringLiteral("[分析] 保存基线失败（%1 / %2）：%3")
                                            .arg(deviceId, metric, error);
            }
            m_cache[deviceId].insert(metric, baseline);
            if (baseline.personalized)
                ++personalizedCount;

            const QString sourceText = fromHourly
                ? QStringLiteral("小时汇总 %1 个").arg(baseline.sampleCount)
                : QStringLiteral("原始样本 %1 条").arg(baseline.sampleCount);

            // 只在“第一次算”或“个体化开/关发生切换”时打详细日志，避免每轮刷屏
            if (!hadPrevious || old.personalized != baseline.personalized) {
                if (baseline.personalized) {
                    qInfo().noquote() << QStringLiteral("[分析] %1 %2 启用个体化阈值：基线 %3%4，波动度 %5 → 阈值 [%6, %7]（%8）")
                                             .arg(deviceId)
                                             .arg(metricDisplayName(metric))
                                             .arg(formatMetricValue(metric, baseline.center))
                                             .arg(metricUnit(metric))
                                             .arg(baseline.spread, 0, 'g', 3)
                                             .arg(formatMetricValue(metric, baseline.lowLimit))
                                             .arg(formatMetricValue(metric, baseline.highLimit))
                                             .arg(sourceText);
                } else if (baseline.sampleCount > 0) {
                    qInfo().noquote() << QStringLiteral("[分析] %1 %2 基线建立中：样本 %3/%4，权重 %5，按人群先验加权过渡到阈值 [%6, %7]")
                                             .arg(deviceId)
                                             .arg(metricDisplayName(metric))
                                             .arg(baseline.sampleCount).arg(m_config.minSamples)
                                             .arg(baseline.weight, 0, 'f', 2)
                                             .arg(formatMetricValue(metric, baseline.lowLimit))
                                             .arg(formatMetricValue(metric, baseline.highLimit));
                }
            }
        }
    }

    qInfo().noquote() << QStringLiteral("[分析] 基线刷新完成：设备 %1 台，已启用个体化阈值的指标 %2 个")
                             .arg(deviceIds.size()).arg(personalizedCount);
}

bool BaselineService::baselineFor(const QString &deviceId, const QString &metric, Baseline &out) const
{
    const auto deviceIt = m_cache.constFind(deviceId);
    if (deviceIt == m_cache.constEnd())
        return false;
    const auto metricIt = deviceIt->constFind(metric);
    if (metricIt == deviceIt->constEnd())
        return false;
    out = metricIt.value();
    return true;
}
