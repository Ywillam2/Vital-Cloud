#include "alertevent.h"

#include <cmath>

QString metricDisplayName(const QString &metric)
{
    if (metric == QLatin1String("hr"))   return QStringLiteral("心率");
    if (metric == QLatin1String("spo2")) return QStringLiteral("血氧饱和度");
    if (metric == QLatin1String("resp")) return QStringLiteral("呼吸率");
    if (metric == QLatin1String("temp")) return QStringLiteral("体温");
    return metric;
}

QString metricUnit(const QString &metric)
{
    if (metric == QLatin1String("hr"))   return QStringLiteral(" bpm");
    if (metric == QLatin1String("spo2")) return QStringLiteral("%");
    if (metric == QLatin1String("resp")) return QStringLiteral(" 次/分");
    if (metric == QLatin1String("temp")) return QStringLiteral(" ℃");
    return QString();
}

QString alertLevelText(int level)
{
    switch (level) {
    case 1: return QStringLiteral("提示");
    case 2: return QStringLiteral("警告");
    case 3: return QStringLiteral("严重");
    default: return QStringLiteral("未知");
    }
}

QString formatMetricValue(const QString &metric, double value)
{
    if (metric == QLatin1String("temp"))
        return QString::number(value, 'f', 1);
    if (metric == QLatin1String("hr") || metric == QLatin1String("spo2") || metric == QLatin1String("resp"))
        return QString::number(static_cast<qint64>(std::llround(value)));
    return QString::number(value);
}
