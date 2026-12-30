#include "vitalrecord.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QStringList>

#include <cmath>

namespace {

const QRegularExpression &deviceIdRegex()
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]{1,32}$"));
    return re;
}

// 取数值字段：字段不存在或为 null → present=false 并返回 true；
// 存在但不是有限数字 → 返回 false。
bool takeNumber(const QJsonObject &obj, const QString &key, bool &present, double &value)
{
    const QJsonValue v = obj.value(key);
    present = false;
    value = 0.0;
    if (v.isUndefined() || v.isNull())
        return true;
    if (!v.isDouble() || !std::isfinite(v.toDouble()))
        return false;
    present = true;
    value = v.toDouble();
    return true;
}

// 取整数字段（小数会被四舍五入）
bool takeInt(const QJsonObject &obj, const QString &key, bool &present, int &value, QString &error)
{
    double d = 0.0;
    if (!takeNumber(obj, key, present, d)) {
        error = QStringLiteral("%1 必须是数字").arg(key);
        return false;
    }
    if (present) {
        // 先判范围再转 int：超出 int 表示范围的 double 直接转是未定义行为（会“折”成另一个数，比如 4294967368 → 72）
        if (!(d >= -2147483648.0 && d <= 2147483647.0)) {
            error = QStringLiteral("%1 数值过大，超出可表示范围").arg(key);
            return false;
        }
        value = static_cast<int>(std::lround(d));
    }
    return true;
}

bool checkRange(QString &error, const QString &name, bool present, double value, double lo, double hi)
{
    if (!present)
        return true;
    if (value < lo || value > hi) {
        error = QStringLiteral("%1 超出合理范围 [%2, %3]，实测 %4").arg(name).arg(lo).arg(hi).arg(value);
        return false;
    }
    return true;
}

} // namespace

QString deviceIdFromTopic(const QString &topic)
{
    const QStringList parts = topic.split(QLatin1Char('/'));
    if (parts.size() != 3)
        return QString();
    if (parts.at(0) != QLatin1String("vital") || parts.at(2) != QLatin1String("up"))
        return QString();
    const QString id = parts.at(1);
    if (!deviceIdRegex().match(id).hasMatch())
        return QString();
    return id;
}

QString deviceIdFromStatusTopic(const QString &topic)
{
    const QStringList parts = topic.split(QLatin1Char('/'));
    if (parts.size() != 3)
        return QString();
    if (parts.at(0) != QLatin1String("vital") || parts.at(2) != QLatin1String("status"))
        return QString();
    const QString id = parts.at(1);
    if (!deviceIdRegex().match(id).hasMatch())
        return QString();
    return id;
}

QString deviceIdFromQualityTopic(const QString &topic)
{
    const QStringList parts = topic.split(QLatin1Char('/'));
    if (parts.size() != 3)
        return QString();
    if (parts.at(0) != QLatin1String("vital") || parts.at(2) != QLatin1String("quality"))
        return QString();
    const QString id = parts.at(1);
    if (!deviceIdRegex().match(id).hasMatch())
        return QString();
    return id;
}

bool parseVitalMessage(const QString &topic, const QByteArray &payload, VitalRecord &out, QString &error)
{
    out = VitalRecord{};
    error.clear();

    const QString deviceId = deviceIdFromTopic(topic);
    if (deviceId.isEmpty()) {
        error = QStringLiteral("主题不符合规范 vital/{deviceId}/up：%1").arg(topic);
        return false;
    }
    out.deviceId = deviceId;

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        error = QStringLiteral("JSON 解析失败：%1（偏移 %2）").arg(parseError.errorString()).arg(parseError.offset);
        return false;
    }
    if (!doc.isObject()) {
        error = QStringLiteral("报文根节点必须是 JSON 对象");
        return false;
    }
    const QJsonObject obj = doc.object();

    // ts：设备时间，Unix 秒；如果对端误传 13 位毫秒时间戳，这里自动换算
    const QJsonValue tsVal = obj.value(QStringLiteral("ts"));
    if (!tsVal.isDouble() || !std::isfinite(tsVal.toDouble())
        || tsVal.toDouble() < 1.0 || tsVal.toDouble() > 9.0e15) {
        error = QStringLiteral("缺少合法的 ts 字段（设备时间，Unix 秒）");
        return false;
    }
    qint64 ts = static_cast<qint64>(tsVal.toDouble());
    if (ts > 100000000000LL)
        ts /= 1000;
    out.ts = ts;

    // msgId：可选，字符串或数字都接受
    const QJsonValue msgVal = obj.value(QStringLiteral("msgId"));
    if (msgVal.isString()) {
        out.msgId = msgVal.toString();
    } else if (msgVal.isDouble()) {
        const double d = msgVal.toDouble();
        if (d >= 0.0 && d <= 9.0e15)   // 超范围就不采纳，避免未定义的整数转换
            out.msgId = QString::number(static_cast<qint64>(d));
    }

    if (!takeInt(obj, QStringLiteral("hr"), out.hasHr, out.hr, error)
        || !takeInt(obj, QStringLiteral("spo2"), out.hasSpo2, out.spo2, error)
        || !takeInt(obj, QStringLiteral("resp"), out.hasResp, out.resp, error)
        || !takeInt(obj, QStringLiteral("battery"), out.hasBattery, out.battery, error)) {
        return false;
    }

    double tempValue = 0.0;
    if (!takeNumber(obj, QStringLiteral("temp"), out.hasTemp, tempValue)) {
        error = QStringLiteral("temp 必须是数字");
        return false;
    }
    if (out.hasTemp)
        out.temp = std::round(tempValue * 10.0) / 10.0;

    const QJsonValue actVal = obj.value(QStringLiteral("activity"));
    if (actVal.isString())
        out.activity = actVal.toString().left(16);

    if (!out.hasAnyVital()) {
        error = QStringLiteral("报文里没有任何生理指标（hr / spo2 / resp / temp 至少给一个）");
        return false;
    }
    return true;
}

bool validateVitalRecord(const VitalRecord &record, qint64 nowSec, QString &error)
{
    error.clear();
    if (record.deviceId.isEmpty()) {
        error = QStringLiteral("缺少设备编号");
        return false;
    }
    if (record.ts < 946684800LL) {   // 2000-01-01 00:00:00 UTC
        error = QStringLiteral("ts=%1 过小（设备时钟未对时？应不早于 2000-01-01）").arg(record.ts);
        return false;
    }
    if (record.ts > nowSec + 86400LL) {
        error = QStringLiteral("ts=%1 比服务器时间超前超过 1 天，疑似设备时钟未对时").arg(record.ts);
        return false;
    }

    // 成人静息参考范围，用于剔除明显伪迹（后续预警阈值是另一套更窄的个体化阈值）
    if (!checkRange(error, QStringLiteral("hr"), record.hasHr, record.hr, 20, 250))
        return false;
    if (!checkRange(error, QStringLiteral("spo2"), record.hasSpo2, record.spo2, 50, 100))
        return false;
    if (!checkRange(error, QStringLiteral("resp"), record.hasResp, record.resp, 4, 60))
        return false;
    if (!checkRange(error, QStringLiteral("temp"), record.hasTemp, record.temp, 30.0, 43.0))
        return false;
    if (!checkRange(error, QStringLiteral("battery"), record.hasBattery, record.battery, 0, 100))
        return false;
    return true;
}
