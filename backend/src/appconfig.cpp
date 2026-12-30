#include "appconfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QStringList>

#include <cmath>

namespace {

QString resolveConfigPath(const QString &pathHint)
{
    if (!pathHint.isEmpty())
        return QFileInfo(pathHint).absoluteFilePath();

    const QString fromEnv = qEnvironmentVariable("VITAL_CLOUD_CONFIG");
    if (!fromEnv.isEmpty())
        return QFileInfo(fromEnv).absoluteFilePath();

    QStringList candidates;
    candidates << QCoreApplication::applicationDirPath() + QStringLiteral("/config.json")
               << QDir::currentPath() + QStringLiteral("/config.json");
#ifdef VITAL_CLOUD_SOURCE_DIR
    candidates << QStringLiteral(VITAL_CLOUD_SOURCE_DIR) + QStringLiteral("/config.json");
#endif
    for (const QString &candidate : candidates) {
        if (QFileInfo::exists(candidate))
            return QFileInfo(candidate).absoluteFilePath();
    }
    return QFileInfo(candidates.first()).absoluteFilePath();
}

bool readString(const QJsonObject &obj, const QString &key, QString &target,
                const QString &fullKey, QString *error)
{
    const QJsonValue value = obj.value(key);
    if (value.isUndefined() || value.isNull())
        return true;          // 缺省：保留结构体里的默认值
    if (!value.isString()) {
        if (error)
            *error = QStringLiteral("配置项 %1 必须是字符串").arg(fullKey);
        return false;
    }
    target = value.toString();
    return true;
}

bool readInt(const QJsonObject &obj, const QString &key, int lo, int hi, int &target,
             const QString &fullKey, QString *error)
{
    const QJsonValue value = obj.value(key);
    if (value.isUndefined() || value.isNull())
        return true;
    const double d = value.toDouble();
    if (!value.isDouble() || !(d >= lo && d <= hi) || d != static_cast<double>(static_cast<int>(d))) {
        if (error)
            *error = QStringLiteral("配置项 %1 必须是 %2 ~ %3 之间的整数，当前值 %4")
                         .arg(fullKey).arg(lo).arg(hi).arg(value.toVariant().toString());
        return false;
    }
    target = static_cast<int>(d);
    return true;
}

bool readBool(const QJsonObject &obj, const QString &key, bool &target,
              const QString &fullKey, QString *error)
{
    const QJsonValue value = obj.value(key);
    if (value.isUndefined() || value.isNull())
        return true;
    if (!value.isBool()) {
        if (error)
            *error = QStringLiteral("配置项 %1 必须是 true 或 false").arg(fullKey);
        return false;
    }
    target = value.toBool();
    return true;
}

bool readDouble(const QJsonObject &obj, const QString &key, double lo, double hi, double &target,
                const QString &fullKey, QString *error)
{
    const QJsonValue value = obj.value(key);
    if (value.isUndefined() || value.isNull())
        return true;
    const double d = value.toDouble();
    if (!value.isDouble() || !std::isfinite(d) || !(d >= lo && d <= hi)) {
        if (error)
            *error = QStringLiteral("配置项 %1 必须是 %2 ~ %3 之间的数字").arg(fullKey).arg(lo).arg(hi);
        return false;
    }
    target = d;
    return true;
}

// 读 {"low": .., "high": ..} 这样的一组阈值
bool readRange(const QJsonObject &parent, const QString &metric, double lo, double hi,
               MetricRange &target, const QString &prefix, QString *error)
{
    const QJsonObject obj = parent.value(metric).toObject();
    if (!readDouble(obj, QStringLiteral("low"), lo, hi, target.low,
                    prefix + metric + QStringLiteral(".low"), error))
        return false;
    if (!readDouble(obj, QStringLiteral("high"), lo, hi, target.high,
                    prefix + metric + QStringLiteral(".high"), error))
        return false;
    if (target.low > target.high) {
        if (error) {
            *error = QStringLiteral("配置项 %1%2：low(%3) 不能大于 high(%4)")
                         .arg(prefix, metric).arg(target.low).arg(target.high);
        }
        return false;
    }
    return true;
}

} // namespace

bool loadAppConfig(const QString &pathHint, AppConfig &out, QString *error)
{
    out = AppConfig{};
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };

    const QString path = resolveConfigPath(pathHint);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("无法读取配置文件 %1：%2（可用 --config 指定路径）")
                        .arg(QDir::toNativeSeparators(path), file.errorString()));
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(QStringLiteral("配置文件 %1 不是合法 JSON：%2（偏移 %3）")
                        .arg(QDir::toNativeSeparators(path), parseError.errorString())
                        .arg(parseError.offset));
    }
    if (!doc.isObject())
        return fail(QStringLiteral("配置文件根节点必须是 JSON 对象：%1").arg(QDir::toNativeSeparators(path)));

    const QJsonObject root = doc.object();
    AppConfig cfg;

    // ---------- mqtt ----------
    const QJsonObject mqtt = root.value(QStringLiteral("mqtt")).toObject();
    if (!readString(mqtt, QStringLiteral("host"), cfg.mqtt.host, QStringLiteral("mqtt.host"), error)
        || !readInt(mqtt, QStringLiteral("port"), 1, 65535, cfg.mqtt.port, QStringLiteral("mqtt.port"), error)
        || !readString(mqtt, QStringLiteral("username"), cfg.mqtt.username, QStringLiteral("mqtt.username"), error)
        || !readString(mqtt, QStringLiteral("password"), cfg.mqtt.password, QStringLiteral("mqtt.password"), error)
        || !readString(mqtt, QStringLiteral("clientId"), cfg.mqtt.clientId, QStringLiteral("mqtt.clientId"), error)
        || !readString(mqtt, QStringLiteral("topicFilter"), cfg.mqtt.topicFilter, QStringLiteral("mqtt.topicFilter"), error)
        || !readString(mqtt, QStringLiteral("statusFilter"), cfg.mqtt.statusFilter, QStringLiteral("mqtt.statusFilter"), error)
        || !readString(mqtt, QStringLiteral("ackFilter"), cfg.mqtt.ackFilter, QStringLiteral("mqtt.ackFilter"), error)
        || !readString(mqtt, QStringLiteral("qualityFilter"), cfg.mqtt.qualityFilter, QStringLiteral("mqtt.qualityFilter"), error)
        || !readInt(mqtt, QStringLiteral("qos"), 0, 2, cfg.mqtt.qos, QStringLiteral("mqtt.qos"), error)
        || !readInt(mqtt, QStringLiteral("keepAliveSec"), 5, 3600, cfg.mqtt.keepAliveSec, QStringLiteral("mqtt.keepAliveSec"), error)) {
        return false;
    }

    // ---------- mysql ----------
    const QJsonObject mysql = root.value(QStringLiteral("mysql")).toObject();
    if (!readString(mysql, QStringLiteral("driver"), cfg.mysql.driver, QStringLiteral("mysql.driver"), error)
        || !readString(mysql, QStringLiteral("odbcDriver"), cfg.mysql.odbcDriver, QStringLiteral("mysql.odbcDriver"), error)
        || !readString(mysql, QStringLiteral("host"), cfg.mysql.host, QStringLiteral("mysql.host"), error)
        || !readInt(mysql, QStringLiteral("port"), 1, 65535, cfg.mysql.port, QStringLiteral("mysql.port"), error)
        || !readString(mysql, QStringLiteral("database"), cfg.mysql.database, QStringLiteral("mysql.database"), error)
        || !readString(mysql, QStringLiteral("username"), cfg.mysql.username, QStringLiteral("mysql.username"), error)
        || !readString(mysql, QStringLiteral("password"), cfg.mysql.password, QStringLiteral("mysql.password"), error)) {
        return false;
    }

    // ---------- http ----------
    const QJsonObject http = root.value(QStringLiteral("http")).toObject();
    if (!readString(http, QStringLiteral("host"), cfg.http.host, QStringLiteral("http.host"), error)
        || !readInt(http, QStringLiteral("port"), 1, 65535, cfg.http.port, QStringLiteral("http.port"), error)
        || !readInt(root, QStringLiteral("onlineWindowSec"), 10, 86400, cfg.onlineWindowSec,
                    QStringLiteral("onlineWindowSec"), error)) {
        return false;
    }

    // ---------- alert（预警引擎） ----------
    const QJsonObject alert = root.value(QStringLiteral("alert")).toObject();
    if (!readBool(alert, QStringLiteral("enabled"), cfg.alert.enabled, QStringLiteral("alert.enabled"), error)
        || !readInt(alert, QStringLiteral("analysisIntervalSec"), 5, 86400, cfg.alert.analysisIntervalSec,
                    QStringLiteral("alert.analysisIntervalSec"), error)
        || !readInt(alert, QStringLiteral("windowHours"), 1, 2160, cfg.alert.windowHours,
                    QStringLiteral("alert.windowHours"), error)
        || !readInt(alert, QStringLiteral("minSamples"), 5, 100000, cfg.alert.minSamples,
                    QStringLiteral("alert.minSamples"), error)
        || !readInt(alert, QStringLiteral("maxSamples"), 20, 200000, cfg.alert.maxSamples,
                    QStringLiteral("alert.maxSamples"), error)
        || !readDouble(alert, QStringLiteral("kSigma"), 1.0, 10.0, cfg.alert.kSigma,
                       QStringLiteral("alert.kSigma"), error)
        || !readDouble(alert, QStringLiteral("ewmaAlpha"), 0.0, 1.0, cfg.alert.ewmaAlpha,
                       QStringLiteral("alert.ewmaAlpha"), error)
        || !readInt(alert, QStringLiteral("persistCount"), 1, 100, cfg.alert.persistCount,
                    QStringLiteral("alert.persistCount"), error)
        || !readInt(alert, QStringLiteral("cooldownSec"), 0, 86400, cfg.alert.cooldownSec,
                    QStringLiteral("alert.cooldownSec"), error)
        || !readString(alert, QStringLiteral("notifyTopic"), cfg.alert.notifyTopic,
                       QStringLiteral("alert.notifyTopic"), error)) {
        return false;
    }

    const QJsonObject minSpread = alert.value(QStringLiteral("minSpread")).toObject();
    if (!readDouble(minSpread, QStringLiteral("hr"), 0.0, 1000.0, cfg.alert.minSpreadHr,
                    QStringLiteral("alert.minSpread.hr"), error)
        || !readDouble(minSpread, QStringLiteral("spo2"), 0.0, 1000.0, cfg.alert.minSpreadSpo2,
                       QStringLiteral("alert.minSpread.spo2"), error)
        || !readDouble(minSpread, QStringLiteral("resp"), 0.0, 1000.0, cfg.alert.minSpreadResp,
                       QStringLiteral("alert.minSpread.resp"), error)
        || !readDouble(minSpread, QStringLiteral("temp"), 0.0, 1000.0, cfg.alert.minSpreadTemp,
                       QStringLiteral("alert.minSpread.temp"), error)) {
        return false;
    }

    const QJsonObject population = alert.value(QStringLiteral("population")).toObject();
    if (!readRange(population, QStringLiteral("hr"), 0.0, 400.0, cfg.alert.populationHr,
                   QStringLiteral("alert.population."), error)
        || !readRange(population, QStringLiteral("spo2"), 0.0, 100.0, cfg.alert.populationSpo2,
                      QStringLiteral("alert.population."), error)
        || !readRange(population, QStringLiteral("resp"), 0.0, 100.0, cfg.alert.populationResp,
                      QStringLiteral("alert.population."), error)
        || !readRange(population, QStringLiteral("temp"), 25.0, 45.0, cfg.alert.populationTemp,
                      QStringLiteral("alert.population."), error)) {
        return false;
    }

    const QJsonObject critical = alert.value(QStringLiteral("critical")).toObject();
    if (!readRange(critical, QStringLiteral("hr"), 0.0, 400.0, cfg.alert.criticalHr,
                   QStringLiteral("alert.critical."), error)
        || !readRange(critical, QStringLiteral("spo2"), 0.0, 100.0, cfg.alert.criticalSpo2,
                      QStringLiteral("alert.critical."), error)
        || !readRange(critical, QStringLiteral("resp"), 0.0, 100.0, cfg.alert.criticalResp,
                      QStringLiteral("alert.critical."), error)
        || !readRange(critical, QStringLiteral("temp"), 25.0, 45.0, cfg.alert.criticalTemp,
                      QStringLiteral("alert.critical."), error)) {
        return false;
    }

    // ---------- alert.risk（v0.7 联合判定：单侧方向 Z / V_k / R_k / L-of-Q） ----------
    const QJsonObject risk = alert.value(QStringLiteral("risk")).toObject();
    {
        RiskConfig &r = cfg.alert.risk;
        const QString p = QStringLiteral("alert.risk.");
        if (!readBool(risk, QStringLiteral("enabled"), r.enabled, p + QStringLiteral("enabled"), error)
            || !readBool(risk, QStringLiteral("restGate"), r.restGate, p + QStringLiteral("restGate"), error)
            || !readBool(risk, QStringLiteral("useVolatility"), r.useVolatility, p + QStringLiteral("useVolatility"), error)
            || !readBool(risk, QStringLiteral("useJoint"), r.useJoint, p + QStringLiteral("useJoint"), error)
            || !readDouble(risk, QStringLiteral("kSingle"), 0.5, 10.0, r.kSingle, p + QStringLiteral("kSingle"), error)
            || !readDouble(risk, QStringLiteral("kJoint"), 0.1, 20.0, r.kJoint, p + QStringLiteral("kJoint"), error)
            || !readDouble(risk, QStringLiteral("kMild"), 0.0, 10.0, r.kMild, p + QStringLiteral("kMild"), error)
            || !readDouble(risk, QStringLiteral("gammaV"), 0.5, 10.0, r.gammaV, p + QStringLiteral("gammaV"), error)
            || !readDouble(risk, QStringLiteral("eta"), 0.0, 10.0, r.eta, p + QStringLiteral("eta"), error)
            || !readInt(risk, QStringLiteral("vShortHours"), 1, 168, r.vShortHours, p + QStringLiteral("vShortHours"), error)
            || !readInt(risk, QStringLiteral("vLongHours"), 12, 2160, r.vLongHours, p + QStringLiteral("vLongHours"), error)
            || !readDouble(risk, QStringLiteral("spo2Red"), 50.0, 100.0, r.spo2Red, p + QStringLiteral("spo2Red"), error)
            || !readDouble(risk, QStringLiteral("tempRed"), 30.0, 45.0, r.tempRed, p + QStringLiteral("tempRed"), error)
            || !readInt(risk, QStringLiteral("gateL"), 1, 100, r.gateL, p + QStringLiteral("gateL"), error)
            || !readInt(risk, QStringLiteral("gateQ"), 1, 100, r.gateQ, p + QStringLiteral("gateQ"), error)) {
            return false;
        }
        const QJsonObject weights = risk.value(QStringLiteral("weights")).toObject();
        if (!readDouble(weights, QStringLiteral("spo2"), 0.0, 10.0, r.weightSpo2, p + QStringLiteral("weights.spo2"), error)
            || !readDouble(weights, QStringLiteral("hr"), 0.0, 10.0, r.weightHr, p + QStringLiteral("weights.hr"), error)
            || !readDouble(weights, QStringLiteral("resp"), 0.0, 10.0, r.weightResp, p + QStringLiteral("weights.resp"), error)
            || !readDouble(weights, QStringLiteral("temp"), 0.0, 10.0, r.weightTemp, p + QStringLiteral("weights.temp"), error)) {
            return false;
        }
        const QJsonObject sigmaMin = risk.value(QStringLiteral("sigmaMin")).toObject();
        if (!readDouble(sigmaMin, QStringLiteral("spo2"), 0.0, 100.0, r.sigmaMinSpo2, p + QStringLiteral("sigmaMin.spo2"), error)
            || !readDouble(sigmaMin, QStringLiteral("hr"), 0.0, 100.0, r.sigmaMinHr, p + QStringLiteral("sigmaMin.hr"), error)
            || !readDouble(sigmaMin, QStringLiteral("resp"), 0.0, 100.0, r.sigmaMinResp, p + QStringLiteral("sigmaMin.resp"), error)
            || !readDouble(sigmaMin, QStringLiteral("temp"), 0.0, 100.0, r.sigmaMinTemp, p + QStringLiteral("sigmaMin.temp"), error)) {
            return false;
        }
        if (r.gateL > r.gateQ)
            return fail(QStringLiteral("配置项 alert.risk.gateL（%1）不能大于 gateQ（%2）").arg(r.gateL).arg(r.gateQ));
        if (r.vShortHours >= r.vLongHours)
            return fail(QStringLiteral("配置项 alert.risk.vShortHours（%1）必须小于 vLongHours（%2）")
                            .arg(r.vShortHours).arg(r.vLongHours));
    }

    // ---------- retention（数据清理） ----------
    const QJsonObject retention = root.value(QStringLiteral("retention")).toObject();
    if (!readBool(retention, QStringLiteral("enabled"), cfg.retention.enabled,
                  QStringLiteral("retention.enabled"), error)
        || !readInt(retention, QStringLiteral("rawDays"), 1, 3650, cfg.retention.rawDays,
                    QStringLiteral("retention.rawDays"), error)
        || !readInt(retention, QStringLiteral("rejectDays"), 1, 3650, cfg.retention.rejectDays,
                    QStringLiteral("retention.rejectDays"), error)
        || !readInt(retention, QStringLiteral("checkIntervalSec"), 60, 86400,
                    cfg.retention.checkIntervalSec, QStringLiteral("retention.checkIntervalSec"), error)) {
        return false;
    }

    // ---------- command（v0.9 云端指令服务） ----------
    const QJsonObject command = root.value(QStringLiteral("command")).toObject();
    if (!readBool(command, QStringLiteral("enabled"), cfg.command.enabled,
                  QStringLiteral("command.enabled"), error)
        || !readInt(command, QStringLiteral("timeoutSec"), 1, 600, cfg.command.timeoutSec,
                    QStringLiteral("command.timeoutSec"), error)) {
        return false;
    }

    // ---------- watchdog（v0.9 数据超时看门狗：连着但不发数据也算失联） ----------
    const QJsonObject watchdog = root.value(QStringLiteral("watchdog")).toObject();
    if (!readBool(watchdog, QStringLiteral("enabled"), cfg.watchdog.enabled,
                  QStringLiteral("watchdog.enabled"), error)
        || !readInt(watchdog, QStringLiteral("timeoutSec"), 5, 86400, cfg.watchdog.timeoutSec,
                    QStringLiteral("watchdog.timeoutSec"), error)
        || !readInt(watchdog, QStringLiteral("checkIntervalSec"), 1, 3600, cfg.watchdog.checkIntervalSec,
                    QStringLiteral("watchdog.checkIntervalSec"), error)) {
        return false;
    }
    if (cfg.watchdog.checkIntervalSec > cfg.watchdog.timeoutSec)
        return fail(QStringLiteral("配置项 watchdog.checkIntervalSec（%1）不能大于 watchdog.timeoutSec（%2）")
                        .arg(cfg.watchdog.checkIntervalSec).arg(cfg.watchdog.timeoutSec));

    // ---------- 语义校验 ----------
    cfg.mqtt.host = cfg.mqtt.host.trimmed();
    cfg.mqtt.clientId = cfg.mqtt.clientId.trimmed();
    cfg.mqtt.topicFilter = cfg.mqtt.topicFilter.trimmed();
    cfg.mqtt.statusFilter = cfg.mqtt.statusFilter.trimmed();
    cfg.mqtt.ackFilter = cfg.mqtt.ackFilter.trimmed();
    cfg.mqtt.qualityFilter = cfg.mqtt.qualityFilter.trimmed();
    if (cfg.mqtt.host.isEmpty())
        return fail(QStringLiteral("配置项 mqtt.host 不能为空"));
    if (cfg.mqtt.clientId.isEmpty())
        return fail(QStringLiteral("配置项 mqtt.clientId 不能为空"));
    if (cfg.mqtt.topicFilter.isEmpty())
        return fail(QStringLiteral("配置项 mqtt.topicFilter 不能为空"));

    cfg.mysql.driver = cfg.mysql.driver.trimmed();
    if (cfg.mysql.driver.isEmpty())
        cfg.mysql.driver = QStringLiteral("auto");
    if (cfg.mysql.driver != QLatin1String("auto") && cfg.mysql.driver != QLatin1String("QMYSQL")
        && cfg.mysql.driver != QLatin1String("QODBC"))
        return fail(QStringLiteral("配置项 mysql.driver 只能是 auto / QMYSQL / QODBC，当前值 %1").arg(cfg.mysql.driver));

    cfg.mysql.host = cfg.mysql.host.trimmed();
    cfg.mysql.database = cfg.mysql.database.trimmed();
    cfg.mysql.username = cfg.mysql.username.trimmed();
    if (cfg.mysql.host.isEmpty())
        return fail(QStringLiteral("配置项 mysql.host 不能为空"));
    if (cfg.mysql.database.isEmpty())
        return fail(QStringLiteral("配置项 mysql.database 不能为空"));
    if (cfg.mysql.username.isEmpty())
        return fail(QStringLiteral("配置项 mysql.username 不能为空"));

    cfg.http.host = cfg.http.host.trimmed();
    if (cfg.http.host.isEmpty())
        return fail(QStringLiteral("配置项 http.host 不能为空（监听所有网卡请写 0.0.0.0）"));

    cfg.alert.notifyTopic = cfg.alert.notifyTopic.trimmed();
    if (cfg.alert.notifyTopic.isEmpty())
        return fail(QStringLiteral("配置项 alert.notifyTopic 不能为空"));
    if (cfg.alert.maxSamples < cfg.alert.minSamples)
        return fail(QStringLiteral("配置项 alert.maxSamples（%1）不能小于 alert.minSamples（%2）")
                        .arg(cfg.alert.maxSamples).arg(cfg.alert.minSamples));

    out = cfg;
    return true;
}
