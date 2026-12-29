// cpp_replay —— 用真实 C++ 引擎回放离线仿真的虚拟队列（"在线引擎复跑"）
//
// 干什么：
//   1. 读 simulate.py 导出的 cohort.csv（patient, ts, spo2, hr, resp, temp, activity）；
//   2. 每个患者按小时重算基线：直接调用真实 BaselineService::computeBaseline / computeVolatility，
//      结果用 rememberBaseline() 塞进 BaselineService 的内存缓存（等价于 refreshNow 定时分析那一步）；
//   3. 每条样本包成 VitalRecord，送进真实 AlertEngine（config 的 alert.risk.enabled=true → v0.7 联合判定）；
//   4. DatabaseManager 用 stub（stub_database.cpp）顶替：insertAlert 只收集事件，不写库；
//   5. 把收到的预警事件写成 TSV（cpp_alerts.tsv），再由 compare_cpp.py 与 Python 离线结果对比。
//
// 用法：
//   replay --cohort cohort.csv --config ../../../backend/config.example.json --out cpp_alerts.tsv
//
// 注意：这不是端到端的 MQTT/MySQL 在线跑；它验证的是"真实 C++ 判定代码在同一份数据上
//      给出与 Python 离线镜像一致的结果"。端到端在线跑用 vital-sim + 真实后端（见本目录 README）。

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QVector>

#include <algorithm>
#include <cmath>

#include "alertengine.h"
#include "appconfig.h"
#include "baselineservice.h"
#include "databasemanager.h"
#include "stub_database.h"
#include "vitalrecord.h"

namespace {

const qint64 kHour = 3600;
// 指标顺序：与 simulate.py / AlertEngine 的约定一致
const char *kMetrics[4] = {"spo2", "hr", "resp", "temp"};

struct Sample {
    qint64 ts = 0;
    bool has[4] = {false, false, false, false};
    double v[4] = {0.0, 0.0, 0.0, 0.0};
    bool walk = false;
};

struct PatientData {
    QString pid;
    QVector<Sample> samples;
    QVector<qint64> tsList;
};

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("vital-replay"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("用真实 C++ 判定引擎回放离线仿真队列（不连 MySQL/MQTT）"));
    parser.addHelpOption();
    parser.addOption(QCommandLineOption(QStringLiteral("cohort"), QStringLiteral("simulate.py --export 导出的 CSV"), QStringLiteral("path"), QStringLiteral("cohort.csv")));
    parser.addOption(QCommandLineOption(QStringLiteral("config"), QStringLiteral("配置文件（用其中的 alert 段；建议 alert.risk.enabled=true）"), QStringLiteral("path"), QStringLiteral("backend/config.example.json")));
    parser.addOption(QCommandLineOption(QStringLiteral("out"), QStringLiteral("输出 TSV 路径"), QStringLiteral("path"), QStringLiteral("cpp_alerts.tsv")));
    parser.process(app);

    // ---------- 1. 配置 ----------
    AppConfig cfg;
    QString error;
    if (!loadAppConfig(parser.value(QStringLiteral("config")), cfg, &error)) {
        qCritical().noquote() << QStringLiteral("配置加载失败：%1").arg(error);
        return 1;
    }
    if (!cfg.alert.risk.enabled) {
        qCritical().noquote() << QStringLiteral("alert.risk.enabled=false：回放 harness 需要 v0.7 联合判定，请在配置里打开");
        return 1;
    }
    const RiskConfig &risk = cfg.alert.risk;
    const bool gated = risk.restGate;
    qInfo().noquote() << QStringLiteral("配置：risk.enabled=true  restGate=%1  useVolatility=%2  useJoint=%3  kSingle=%4 kJoint=%5 gammaV=%6 gate=%7/%8")
                             .arg(gated ? 1 : 0).arg(risk.useVolatility ? 1 : 0).arg(risk.useJoint ? 1 : 0)
                             .arg(risk.kSingle).arg(risk.kJoint).arg(risk.gammaV).arg(risk.gateL).arg(risk.gateQ);

    // ---------- 2. 读 cohort.csv ----------
    QFile f(parser.value(QStringLiteral("cohort")));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qCritical().noquote() << QStringLiteral("打不开 cohort.csv：%1").arg(f.errorString());
        return 1;
    }
    QTextStream in(&f);
    in.readLine();   // 表头
    QVector<PatientData> patients;
    QHash<QString, int> pidIndex;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.isEmpty())
            continue;
        const QStringList p = line.split(QLatin1Char(','));
        if (p.size() < 7)
            continue;
        const QString pid = p.at(0);
        int idx = pidIndex.value(pid, -1);
        if (idx < 0) {
            PatientData pd;
            pd.pid = pid;
            patients.append(pd);
            idx = patients.size() - 1;
            pidIndex.insert(pid, idx);
        }
        Sample s;
        s.ts = p.at(1).toLongLong();
        const int cols[4] = {2, 3, 4, 5};
        for (int m = 0; m < 4; ++m) {
            const QString &cell = p.at(cols[m]);
            if (!cell.isEmpty()) {
                s.has[m] = true;
                s.v[m] = cell.toDouble();
            }
        }
        s.walk = p.at(6).compare(QLatin1String("walk"), Qt::CaseInsensitive) == 0;
        PatientData &pd = patients[idx];
        pd.samples.append(s);
        pd.tsList.append(s.ts);
    }
    qInfo().noquote() << QStringLiteral("读入患者 %1 名").arg(patients.size());

    // ---------- 3. 逐患者回放 ----------
    DatabaseManager database(cfg.mysql);        // stub：不连库
    BaselineService baselines(&database, cfg.alert);
    AlertEngine engine(&database, &baselines, cfg.alert);

    for (const PatientData &pd : patients) {
        const QVector<Sample> &ss = pd.samples;
        const int n = ss.size();
        if (n == 0)
            continue;
        const qint64 H = ss.last().ts / kHour + 1;
        int endIdx = 0;    // ts < nowTs 的样本数（基线只用这些）
        int evalIdx = 0;   // 已送去判定的样本指针

        for (qint64 hi = 0; hi < H; ++hi) {
            const qint64 nowTs = hi * kHour;
            while (endIdx < n && ss.at(endIdx).ts < nowTs)
                ++endIdx;

            // ---- 3.1 该小时的基线（等价于 BaselineService::refreshNow 的“取样本 → computeBaseline”）----
            for (int m = 0; m < 4; ++m) {
                const QString metric = QString::fromLatin1(kMetrics[m]);
                const qint64 fromTs = nowTs - static_cast<qint64>(cfg.alert.windowHours) * kHour;
                const int s0 = int(std::lower_bound(pd.tsList.cbegin(), pd.tsList.cbegin() + endIdx, fromTs)
                                   - pd.tsList.cbegin());

                // 小时桶均值（静息门控时跳过活动段样本）
                QVector<double> bucketAvg;
                qint64 curH = -1;
                double sum = 0.0;
                int cnt = 0;
                auto flush = [&]() {
                    if (curH >= 0 && cnt > 0)
                        bucketAvg.append(sum / static_cast<double>(cnt));
                };
                for (int i = s0; i < endIdx; ++i) {
                    const Sample &s = ss.at(i);
                    if ((gated && s.walk) || !s.has[m])
                        continue;
                    const qint64 h = s.ts / kHour;
                    if (h != curH) {
                        flush();
                        curH = h;
                        sum = 0.0;
                        cnt = 0;
                    }
                    sum += s.v[m];
                    ++cnt;
                }
                flush();

                QVector<double> values;
                if (bucketAvg.size() >= cfg.alert.minSamples) {
                    values = bucketAvg;
                } else {
                    // 退回窗口内最新 maxSamples 条原始样本（倒序收 → 翻回正序）
                    for (int i = endIdx - 1; i >= s0 && values.size() < cfg.alert.maxSamples; --i) {
                        const Sample &s = ss.at(i);
                        if ((gated && s.walk) || !s.has[m])
                            continue;
                        values.append(s.v[m]);
                    }
                    std::reverse(values.begin(), values.end());
                }

                Baseline b = BaselineService::computeBaseline(pd.pid, metric, values, 0, 0, cfg.alert);

                if (risk.useVolatility) {
                    QVector<qint64> vTs;
                    QVector<double> vVals;
                    const qint64 vFrom = nowTs - static_cast<qint64>(risk.vLongHours) * kHour;
                    const int v0 = int(std::lower_bound(pd.tsList.cbegin(), pd.tsList.cbegin() + endIdx, vFrom)
                                       - pd.tsList.cbegin());
                    for (int i = v0; i < endIdx; ++i) {
                        const Sample &s = ss.at(i);
                        if ((gated && s.walk) || !s.has[m])
                            continue;
                        vTs.append(s.ts);
                        vVals.append(s.v[m]);
                    }
                    BaselineService::computeVolatility(vTs, vVals, nowTs, risk.vShortHours, risk.vLongHours,
                                                      risk.sigmaMinFor(metric),
                                                      b.volShort, b.volLong, b.volRatio);
                }
                baselines.rememberBaseline(b);
            }

            // ---- 3.2 这一小时里的样本：送进真实 AlertEngine ----
            const qint64 nextTs = nowTs + kHour;
            while (evalIdx < n && ss.at(evalIdx).ts < nextTs) {
                const Sample &s = ss.at(evalIdx);
                ++evalIdx;
                VitalRecord rec;
                rec.deviceId = pd.pid;
                rec.ts = s.ts;
                rec.activity = s.walk ? QStringLiteral("walk") : QStringLiteral("still");
                if (s.has[0]) { rec.hasSpo2 = true; rec.spo2 = static_cast<int>(std::llround(s.v[0])); }
                if (s.has[1]) { rec.hasHr = true; rec.hr = static_cast<int>(std::llround(s.v[1])); }
                if (s.has[2]) { rec.hasResp = true; rec.resp = static_cast<int>(std::llround(s.v[2])); }
                if (s.has[3]) { rec.hasTemp = true; rec.temp = s.v[3]; }
                engine.evaluate(rec);
            }
        }
    }

    // ---------- 4. 写预警事件 TSV ----------
    QFile out(parser.value(QStringLiteral("out")));
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qCritical().noquote() << QStringLiteral("写不了输出文件：%1").arg(out.errorString());
        return 1;
    }
    QTextStream os(&out);
    os << "patient\tts\tmetric\talert_type\tlevel\ttrigger_rule\trisk_score\tz_score\tvol_ratio\tconsecutive\tmessage\n";
    for (const AlertEvent &e : g_recordedAlerts) {
        os << e.deviceId << '\t' << e.ts << '\t' << e.metric << '\t' << e.alertType << '\t' << e.level << '\t'
           << e.triggerRule << '\t' << QString::number(e.riskScore, 'f', 3) << '\t'
           << QString::number(e.zScore, 'f', 3) << '\t' << QString::number(e.volRatio, 'f', 3) << '\t'
           << e.consecutiveCount << '\t' << e.message << '\n';
    }
    out.close();
    qInfo().noquote() << QStringLiteral("回放完成：预警事件 %1 条 → %2")
                             .arg(g_recordedAlerts.size())
                             .arg(parser.value(QStringLiteral("out")));
    return 0;
}
