#include "alertengine.h"

#include <QDebug>
#include <QStringList>

#include <cmath>

#include "baseline.h"
#include "baselineservice.h"
#include "databasemanager.h"
#include "vitalrecord.h"

namespace {

// v0.7 联合判定用的 4 个指标（顺序也决定 Z 相同时的优先级）
const QStringList &riskMetricNames()
{
    static const QStringList list = {
        QStringLiteral("spo2"), QStringLiteral("hr"), QStringLiteral("resp"), QStringLiteral("temp"),
    };
    return list;
}

// 活动段判定：这些 activity 值算"在动"，静息门控打开时整条样本不参与判定。
// 空 / still / rest / sleep 等都当静息（固件没有 IMU 时 activity 为空 → 不影响旧行为）。
bool isActiveActivity(const QString &activity)
{
    const QString a = activity.trimmed().toLower();
    static const QStringList active = {
        QStringLiteral("walk"), QStringLiteral("walking"), QStringLiteral("run"), QStringLiteral("running"),
        QStringLiteral("move"), QStringLiteral("moving"), QStringLiteral("active"), QStringLiteral("exercise"),
    };
    return active.contains(a);
}

struct MetricState {
    bool has = false;
    double value = 0.0;
    double center = 0.0;
    double spread = 1.0;
    double z = 0.0;       // 方向感知单侧 Z（SpO2 取低侧，其余取高侧），<0 截成 0
    double vol = 1.0;     // 波动度放大比 V_k（=1 表示没算/中性）
    bool personalized = false;
};

} // namespace

AlertEngine::AlertEngine(DatabaseManager *database, BaselineService *baselines,
                         const AlertConfig &config, QObject *parent)
    : QObject(parent), m_database(database), m_baselines(baselines), m_config(config)
{
}

void AlertEngine::evaluate(const VitalRecord &record)
{
    if (!m_config.enabled)
        return;
    if (m_config.risk.enabled) {
        evaluateRisk(record);
        return;
    }
    if (record.hasHr)
        evaluateMetric(record, QStringLiteral("hr"), record.hr);
    if (record.hasSpo2)
        evaluateMetric(record, QStringLiteral("spo2"), record.spo2);
    if (record.hasResp)
        evaluateMetric(record, QStringLiteral("resp"), record.resp);
    if (record.hasTemp)
        evaluateMetric(record, QStringLiteral("temp"), record.temp);
}

// =====================================================================
// 旧版（v0.4）：逐指标阈值 + 连续确认 + 分级 + 同指标同方向冷却
// =====================================================================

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

// =====================================================================
// v0.7：联合判定（单侧方向 Z + V_k + R_k + L-of-Q）
//   对应《数学公式.md》§5：
//     Z_SpO2 = max(0, (中心 − x) / 波动度)        （血氧只看"低"）
//     Z_HR/Resp/Temp = max(0, (x − 中心) / 波动度)（其余只看"高"）
//     R_k = Σ w_p·Z_p + η·Σ w_p·max(0, V_p − 1)
//     A_k = ① ∃p Z_p>K_single 或绝对红线 | ② R_k>K_joint | ③ ∃p∈{SpO2,HR} V_p>γ_V 且 Z_p>K_mild
//     Alert(k) = 最近 Q 个有效样本中 ≥ L 个 A_j=1
// =====================================================================

void AlertEngine::evaluateRisk(const VitalRecord &record)
{
    const RiskConfig &risk = m_config.risk;

    // 0) 静息门控：活动段（walk 等）整条不判定（基线那边也已把活动段样本排除）
    if (risk.restGate && isActiveActivity(record.activity))
        return;

    // 1) 各指标：取基线（没有 → 人群先验兜底）→ 单侧 Z、V_k
    const QStringList &names = riskMetricNames();
    const bool present[4] = {record.hasSpo2, record.hasHr, record.hasResp, record.hasTemp};
    const double values[4] = {static_cast<double>(record.spo2), static_cast<double>(record.hr),
                              static_cast<double>(record.resp), record.temp};
    MetricState st[4];
    for (int i = 0; i < 4; ++i) {
        st[i].has = present[i];
        if (!present[i])
            continue;
        st[i].value = values[i];

        Baseline b;
        if (m_baselines->baselineFor(record.deviceId, names.at(i), b)) {
            st[i].center = b.center;
            st[i].spread = qMax(b.spread, 1e-9);
            st[i].personalized = b.personalized;
            st[i].vol = risk.useVolatility ? qMax(b.volRatio, 0.01) : 1.0;
        } else {
            // 基线还没算出来：按 computeBaseline 的“0 样本”分支用人群先验兜底
            const MetricRange pop = m_config.populationFor(names.at(i));
            st[i].center = (pop.low + pop.high) / 2.0;
            st[i].spread = qMax((pop.high - pop.low) / (2.0 * m_config.kSigma), 1e-9);
            st[i].personalized = false;
            st[i].vol = 1.0;
        }
        const double rawZ = names.at(i) == QLatin1String("spo2")
                                ? (st[i].center - st[i].value) / st[i].spread
                                : (st[i].value - st[i].center) / st[i].spread;
        st[i].z = qMax(0.0, rawZ);
    }

    // 2) 三个条件
    // ① 单指标严重越界（Z > kSingle）或绝对红线（静息 SpO2 < spo2Red、Temp ≥ tempRed）
    bool cond1 = false;
    bool critical = false;
    bool redLine = false;
    double maxSingleZ = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (!st[i].has)
            continue;
        if (st[i].z > risk.kSingle) {
            cond1 = true;
            maxSingleZ = qMax(maxSingleZ, st[i].z);
        }
        // 现有危急值区间只取“坏的方向”：血氧 ≤ 下限，其余 ≥ 上限 → 3 级（仅用于分级，不单独触发）
        const MetricRange crit = m_config.criticalFor(names.at(i));
        const bool highBad = names.at(i) != QLatin1String("spo2");
        if (highBad ? st[i].value >= crit.high : st[i].value <= crit.low)
            critical = true;
    }
    if (record.hasSpo2 && record.spo2 < risk.spo2Red) {
        cond1 = true;
        redLine = true;
    }
    if (record.hasTemp && record.temp >= risk.tempRed) {
        cond1 = true;
        redLine = true;
    }

    // ② 多参数联合风险 R_k
    double riskScore = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (!st[i].has)
            continue;
        const double w = risk.weightFor(names.at(i));
        riskScore += w * st[i].z;
        if (risk.useVolatility)
            riskScore += risk.eta * w * qMax(0.0, st[i].vol - 1.0);
    }
    const bool cond2 = risk.useJoint && riskScore > risk.kJoint;

    // ③ 波动度失稳：核心指标（SpO2、HR）V_k > gammaV 且 Z > kMild
    bool cond3 = false;
    if (risk.useVolatility) {
        for (int i = 0; i < 4; ++i) {
            const bool core = names.at(i) == QLatin1String("spo2") || names.at(i) == QLatin1String("hr");
            if (st[i].has && core && st[i].vol > risk.gammaV && st[i].z > risk.kMild)
                cond3 = true;
        }
    }

    // 3) L-of-Q 持续门控：最近 gateQ 个有效样本里 ≥ gateL 个异常才报
    QVector<int> &win = m_gateWindows[record.deviceId];
    win.append((cond1 || cond2 || cond3) ? 1 : 0);
    while (win.size() > risk.gateQ)
        win.removeFirst();
    int hits = 0;
    for (const int v : win)
        hits += v;
    if (hits < risk.gateL)
        return;

    // 4) 分级：危急值→3；单指标越界≥1 个波动度 / 红线 / 联合命中→2；仅波动失稳→1
    int level = 0;
    if (cond1) {
        if (critical)
            level = 3;
        else if (redLine)
            level = 2;
        else
            level = maxSingleZ >= risk.kSingle + 1.0 ? 2 : 1;
    }
    if (cond2)
        level = qMax(level, 2);
    if (cond3 && level == 0)
        level = 1;
    if (level == 0)
        level = 1;

    // 5) 冷却：设备级，冷却期内、级别没升 → 不重复报
    const RememberedAlert &last = m_lastDeviceAlerts[record.deviceId];
    if (last.exists) {
        const qint64 elapsed = record.ts - last.ts;
        if (elapsed >= 0 && elapsed < m_config.cooldownSec && level <= last.level)
            return;
    }

    // 6) 主指标 = 触发时 Z 最大的那个（missing 的不参与）
    int primary = -1;
    double bestZ = -1.0;
    for (int i = 0; i < 4; ++i) {
        if (st[i].has && st[i].z > bestZ) {
            bestZ = st[i].z;
            primary = i;
        }
    }
    if (primary < 0)
        return;   // 没有任何指标（理论上不会发生：没有任何指标时 abnormal 必为 false）

    const QString &pm = names.at(primary);
    const int direction = pm == QLatin1String("spo2") ? -1 : 1;
    const MetricState &ps = st[primary];

    // 触发规则文本：single / joint / volatility（同时命中用 + 连接）
    QStringList rules;
    if (cond1)
        rules << QStringLiteral("single");
    if (cond2)
        rules << QStringLiteral("joint");
    if (cond3)
        rules << QStringLiteral("volatility");
    const QString triggerRule = rules.join(QLatin1Char('+'));

    // 单指标边界（center ± kSingle × spread），只用于展示“被突破的阈值”
    const double boundary = direction < 0 ? ps.center - risk.kSingle * ps.spread
                                          : ps.center + risk.kSingle * ps.spread;

    // 7) 组装事件
    AlertEvent event;
    event.deviceId = record.deviceId;
    event.ts = record.ts;
    event.metric = pm;
    event.alertType = pm + (direction < 0 ? QStringLiteral("_low") : QStringLiteral("_high"));
    event.direction = direction;
    event.level = level;
    event.value = ps.value;
    event.threshold = boundary;
    event.baselineCenter = ps.center;
    event.baselineSpread = ps.spread;
    event.personalized = ps.personalized;
    event.consecutiveCount = hits;
    event.triggerRule = triggerRule;
    event.riskScore = riskScore;
    event.zScore = ps.z;
    event.volRatio = ps.vol;

    // 8) 人话解释：主指标 + 阈值 + 哪条条件触发 + 各指标 Z + R + L/Q 计数
    {
        const QString name = metricDisplayName(pm);
        const QString unit = metricUnit(pm);
        const QString relation = direction < 0 ? QStringLiteral("低于") : QStringLiteral("高于");
        const QString centerText = formatMetricValue(pm, ps.center);
        QStringList ruleParts;
        if (cond1) {
            // 条件① 有两种来路：Z > kSingle，或绝对红线（静息 SpO2 < spo2Red / Temp ≥ tempRed）
            if (redLine && maxSingleZ <= risk.kSingle) {
                ruleParts << QStringLiteral("绝对红线（静息血氧 <%1% 或 体温 ≥%2℃）")
                                 .arg(risk.spo2Red, 0, 'f', 0).arg(risk.tempRed, 0, 'f', 1);
            } else {
                ruleParts << QStringLiteral("单指标超限 Z=%1>%2")
                                 .arg(ps.z, 0, 'f', 1).arg(risk.kSingle, 0, 'f', 1);
            }
            if (redLine && maxSingleZ > risk.kSingle)
                ruleParts << QStringLiteral("同时命中绝对红线（静息血氧 <%1%）").arg(risk.spo2Red, 0, 'f', 0);
        }
        if (cond2)
            ruleParts << QStringLiteral("多参数联合 R=%1>%2")
                             .arg(riskScore, 0, 'f', 2).arg(risk.kJoint, 0, 'f', 1);
        if (cond3)
            ruleParts << QStringLiteral("波动度失稳 V=%1>%2 且 Z>%3")
                             .arg(ps.vol, 0, 'f', 2).arg(risk.gammaV, 0, 'f', 1).arg(risk.kMild, 0, 'f', 1);
        QStringList zParts;
        for (int i = 0; i < 4; ++i) {
            if (st[i].has)
                zParts << QStringLiteral("%1 %2").arg(metricDisplayName(names.at(i))).arg(st[i].z, 0, 'f', 1);
        }
        event.message = QStringLiteral("%1 %2%3 %4阈值 %5%3（%6基线 %7%3，波动度 %8）：%9；R=%10；Z[%11]；连续 %12 次有效采样中 %13 次异常")
                            .arg(name)
                            .arg(formatMetricValue(pm, ps.value))
                            .arg(unit)
                            .arg(relation)
                            .arg(formatMetricValue(pm, boundary))
                            .arg(ps.personalized ? QString() : QStringLiteral("人群先验，"))
                            .arg(centerText)
                            .arg(ps.spread, 0, 'g', 3)
                            .arg(ruleParts.join(QStringLiteral("；")))
                            .arg(riskScore, 0, 'f', 2)
                            .arg(zParts.join(QStringLiteral(" / ")))
                            .arg(hits)
                            .arg(risk.gateQ);
    }

    QString error;
    if (!m_database->insertAlert(event, &event.id, &error)) {
        qWarning().noquote() << QStringLiteral("[预警] 写入 alert_event 失败：%1").arg(error);
        return;
    }

    RememberedAlert &remembered = m_lastDeviceAlerts[record.deviceId];
    remembered.exists = true;
    remembered.ts = record.ts;
    remembered.level = level;

    qInfo().noquote() << QStringLiteral("[预警] 设备=%1 类型=%2 规则=%3 级别=%4（%5） %6")
                             .arg(event.deviceId, event.alertType, event.triggerRule)
                             .arg(level)
                             .arg(alertLevelText(level))
                             .arg(event.message);
    emit alertRaised(event);
}
