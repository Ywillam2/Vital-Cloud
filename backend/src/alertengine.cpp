#include "alertengine.h"

#include <QDebug>

#include "baseline.h"
#include "baselineservice.h"
#include "databasemanager.h"
#include "vitalrecord.h"

AlertEngine::AlertEngine(DatabaseManager *database, BaselineService *baselines,
                         const AlertConfig &config, QObject *parent)
    : QObject(parent), m_database(database), m_baselines(baselines), m_config(config)
{
}

void AlertEngine::evaluate(const VitalRecord &record)
{
    if (!m_config.enabled)
        return;
    if (record.hasHr)
        evaluateMetric(record, QStringLiteral("hr"), record.hr);
    if (record.hasSpo2)
        evaluateMetric(record, QStringLiteral("spo2"), record.spo2);
    if (record.hasResp)
        evaluateMetric(record, QStringLiteral("resp"), record.resp);
    if (record.hasTemp)
        evaluateMetric(record, QStringLiteral("temp"), record.temp);
}

void AlertEngine::evaluateMetric(const VitalRecord &record, const QString &metric, double value)
{
    // 1) 取基线；内存里还没有（设备刚出现、定时分析还没跑过）就用人群通用阈值兜底
    Baseline baseline;
    if (!m_baselines->baselineFor(record.deviceId, metric, baseline)) {
        baseline = Baseline{};
        baseline.deviceId = record.deviceId;
        baseline.metric = metric;
        const MetricRange population = m_config.populationFor(metric);
        baseline.lowLimit = population.low;
        baseline.highLimit = population.high;
        // baseline.personalized 默认 false、valid 默认 false → 走通用阈值
    }

    const QString key = record.deviceId + QLatin1Char('|') + metric;
    Streak &streak = m_streaks[key];

    // 2) 越界方向
    int direction = 0;
    if (value < baseline.lowLimit)
        direction = -1;
    else if (value > baseline.highLimit)
        direction = 1;

    if (direction == 0) {
        streak.direction = 0;
        streak.consecutive = 0;
        return;
    }
    if (streak.direction == direction) {
        ++streak.consecutive;
    } else {
        streak.direction = direction;
        streak.consecutive = 1;
    }
    if (streak.consecutive < m_config.persistCount)
        return;   // 还没达到“连续 N 次”，先不报

    // 3) 分级：危急值 → 3 级；越界幅度 ≥ 1 个波动度 → 2 级；否则 1 级
    const MetricRange critical = m_config.criticalFor(metric);
    const bool isCritical = direction < 0 ? value <= critical.low : value >= critical.high;
    int level = 1;
    if (isCritical) {
        level = 3;
    } else if (baseline.personalized && baseline.spread > 0.0) {
        const double limit = direction < 0 ? baseline.lowLimit : baseline.highLimit;
        const double exceed = direction < 0 ? (limit - value) : (value - limit);
        level = exceed >= baseline.spread ? 2 : 1;
    } else {
        level = 2;   // 人群通用阈值命中：按警告处理
    }

    // 4) 冷却：同方向、冷却期内、级别没升 → 不重复报
    const RememberedAlert &last = m_lastAlerts[key];
    if (last.exists && last.direction == direction) {
        const qint64 elapsed = record.ts - last.ts;
        if (elapsed >= 0 && elapsed < m_config.cooldownSec && level <= last.level)
            return;
    }

    // 5) 生成事件并落库
    AlertEvent event;
    event.deviceId = record.deviceId;
    event.ts = record.ts;
    event.metric = metric;
    event.alertType = metric + (direction < 0 ? QStringLiteral("_low") : QStringLiteral("_high"));
    event.direction = direction;
    event.level = level;
    event.value = value;
    event.threshold = direction < 0 ? baseline.lowLimit : baseline.highLimit;
    event.baselineCenter = baseline.center;
    event.baselineSpread = baseline.spread;
    event.personalized = baseline.personalized;
    event.consecutiveCount = streak.consecutive;
    event.message = buildMessage(metric, value, baseline, direction, streak.consecutive);

    QString error;
    if (!m_database->insertAlert(event, &event.id, &error)) {
        qWarning().noquote() << QStringLiteral("[预警] 写入 alert_event 失败：%1").arg(error);
        return;
    }

    RememberedAlert &remembered = m_lastAlerts[key];
    remembered.exists = true;
    remembered.ts = record.ts;
    remembered.level = level;
    remembered.direction = direction;

    qInfo().noquote() << QStringLiteral("[预警] 设备=%1 类型=%2 级别=%3（%4） %5")
                             .arg(event.deviceId, event.alertType)
                             .arg(level)
                             .arg(alertLevelText(level))
                             .arg(event.message);
    emit alertRaised(event);
}

QString AlertEngine::buildMessage(const QString &metric, double value, const Baseline &baseline,
                                  int direction, int consecutive) const
{
    const QString name = metricDisplayName(metric);
    const QString unit = metricUnit(metric);
    const QString valueText = formatMetricValue(metric, value);
    const QString limitText = formatMetricValue(
        metric, direction < 0 ? baseline.lowLimit : baseline.highLimit);
    const QString centerText = formatMetricValue(metric, baseline.center);
    const QString relation = direction < 0 ? QStringLiteral("低于") : QStringLiteral("高于");
    const QString which = direction < 0 ? QStringLiteral("下限") : QStringLiteral("上限");

    if (baseline.personalized) {
        return QStringLiteral("%1 %2%3 %4个人动态阈值%5 %6%3（基线 %7%3，波动度 %8，连续 %9 次采样）")
            .arg(name)
            .arg(valueText)
            .arg(unit)
            .arg(relation)
            .arg(which)
            .arg(limitText)
            .arg(centerText)
            .arg(baseline.spread, 0, 'g', 3)
            .arg(consecutive);
    }
    // 冷启动过渡期：样本已有一些、但还没到 minSamples，阈值是“人群先验 ↔ 个人基线”的加权混合
    if (baseline.weight > 0.0) {
        const QString progress = QStringLiteral("样本 %1/%2，权重 %3")
                                     .arg(baseline.sampleCount)
                                     .arg(m_config.minSamples)
                                     .arg(baseline.weight, 0, 'f', 2);
        return QStringLiteral("%1 %2%3 %4当前动态阈值%5 %6%3（个人基线建立中：%7，正从人群参考向个人基线加权过渡，连续 %8 次采样）")
            .arg(name)
            .arg(valueText)
            .arg(unit)
            .arg(relation)
            .arg(which)
            .arg(limitText)
            .arg(progress)
            .arg(consecutive);
    }
    return QStringLiteral("%1 %2%3 %4通用参考阈值 %5%3（个人基线建立中：样本 %6/%7，暂按人群通用阈值判定，连续 %8 次采样）")
        .arg(name)
        .arg(valueText)
        .arg(unit)
        .arg(relation)
        .arg(limitText)
        .arg(baseline.sampleCount)
        .arg(m_config.minSamples)
        .arg(consecutive);
}
