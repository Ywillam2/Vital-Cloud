#include "ingestservice.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include "databasemanager.h"
#include "vitalrecord.h"

namespace {

QString vitalsText(const VitalRecord &r)
{
    QStringList parts;
    if (r.hasHr)
        parts << QStringLiteral("心率 %1 bpm").arg(r.hr);
    if (r.hasSpo2)
        parts << QStringLiteral("血氧 %1 %").arg(r.spo2);
    if (r.hasResp)
        parts << QStringLiteral("呼吸 %1 次/分").arg(r.resp);
    if (r.hasTemp)
        parts << QStringLiteral("体温 %1 ℃").arg(r.temp);
    if (r.hasBattery)
        parts << QStringLiteral("电量 %1 %").arg(r.battery);
    return parts.join(QStringLiteral("，"));
}

} // namespace

IngestService::IngestService(DatabaseManager *db, QObject *parent)
    : QObject(parent), m_db(db)
{
}

void IngestService::reject(const QString &deviceId, const QString &topic, const QByteArray &payload,
                           const QString &reason)
{
    ++m_counters.rejected;
    QString dbError;
    if (!m_db->insertReject(deviceId, topic, payload, reason, &dbError))
        qWarning().noquote() << QStringLiteral("[拒收表写入失败] %1").arg(dbError);
}

void IngestService::handleMessage(const QString &topic, const QByteArray &payload)
{
    ++m_counters.received;

    // 0) 设备硬件状态主题（vital/{deviceId}/quality，v0.9）走单独分支，不当成生理数据
    if (topic.endsWith(QLatin1String("/quality"))) {
        handleQualityMessage(topic, payload);
        return;
    }

    // 0) 设备在线状态主题（vital/{deviceId}/status）走单独分支，不当成生理数据
    if (topic.endsWith(QLatin1String("/status"))) {
        handleStatusMessage(topic, payload);
        return;
    }

    // 1) 解析
    VitalRecord record;
    QString error;
    if (!parseVitalMessage(topic, payload, record, error)) {
        reject(deviceIdFromTopic(topic), topic, payload, error);
        qWarning().noquote() << QStringLiteral("[拒收] 主题=%1 原因=%2 原报文=%3")
                                    .arg(topic, error, QString::fromUtf8(payload.left(200)));
        return;
    }

    // 2) 范围校验（剔除伪迹/脏数据）
    if (!validateVitalRecord(record, QDateTime::currentSecsSinceEpoch(), error)) {
        reject(record.deviceId, topic, payload, error);
        qWarning().noquote() << QStringLiteral("[拒收] 设备=%1 原因=%2").arg(record.deviceId, error);
        return;
    }

    // 3) 入库（同设备同秒只留一条）
    QString dbError;
    const DatabaseManager::InsertResult result =
        m_db->insertVitalRecord(record, QString::fromUtf8(payload), &dbError);
    switch (result) {
    case DatabaseManager::InsertResult::Inserted:
        ++m_counters.inserted;
        if (!m_db->touchDevice(record.deviceId, record.ts, &dbError))
            qWarning().noquote() << QStringLiteral("[设备登记失败] %1").arg(dbError);
        // v0.3：顺手把各指标累加进小时汇总桶（给 15 天的个体化基线用）
        if (!m_db->addHourlySamples(record, &dbError))
            qWarning().noquote() << QStringLiteral("[小时汇总失败] %1").arg(dbError);
        // v0.4：同时累加进日级汇总桶（长周期趋势查询用）
        if (!m_db->addDailySamples(record, &dbError))
            qWarning().noquote() << QStringLiteral("[日级汇总失败] %1").arg(dbError);
        qInfo().noquote() << QStringLiteral("[入库] 设备=%1 ts=%2 %3")
                                 .arg(record.deviceId).arg(record.ts).arg(vitalsText(record));
        emit recordStored(record);
        break;
    case DatabaseManager::InsertResult::Duplicate:
        ++m_counters.duplicate;
        qInfo().noquote() << QStringLiteral("[去重] 设备=%1 ts=%2 已存在，忽略重复报文")
                                 .arg(record.deviceId).arg(record.ts);
        break;
    case DatabaseManager::InsertResult::Error:
        ++m_counters.failed;
        qWarning().noquote() << QStringLiteral("[写库失败] 设备=%1 原因=%2").arg(record.deviceId, dbError);
        break;
    }
}

void IngestService::handleStatusMessage(const QString &topic, const QByteArray &payload)
{
    const QString deviceId = deviceIdFromStatusTopic(topic);
    if (deviceId.isEmpty()) {
        qWarning().noquote() << QStringLiteral("[状态] 忽略非法的状态主题：%1").arg(topic);
        return;
    }

    // 载荷约定：纯文本 online / offline，或者 JSON {"status":"online"}（都转小写比较）
    QString text = QString::fromUtf8(payload).trimmed();
    if (text.startsWith(QLatin1Char('{'))) {
        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        if (doc.isObject())
            text = doc.object().value(QStringLiteral("status")).toString().trimmed();
    }
    const QString lower = text.toLower();
    if (lower != QLatin1String("online") && lower != QLatin1String("offline")) {
        qWarning().noquote() << QStringLiteral("[状态] 设备=%1 状态载荷无法识别：%2")
                                    .arg(deviceId, text.left(50));
        return;
    }

    const bool online = (lower == QLatin1String("online"));
    QString dbError;
    if (!m_db->setDeviceOnline(deviceId, online, &dbError)) {
        qWarning().noquote() << QStringLiteral("[状态] 写入设备在线状态失败：%1").arg(dbError);
        return;
    }
    qInfo().noquote() << QStringLiteral("[状态] 设备=%1 %2")
                             .arg(deviceId, online ? QStringLiteral("上线") : QStringLiteral("离线"));
}

void IngestService::handleQualityMessage(const QString &topic, const QByteArray &payload)
{
    const QString deviceId = deviceIdFromQualityTopic(topic);
    if (deviceId.isEmpty()) {
        qWarning().noquote() << QStringLiteral("[硬件状态] 忽略非法的硬件状态主题：%1").arg(topic);
        return;
    }

    // 载荷：{"state":"finger_off","ts":176...}；也接受纯文本 state（ts 用云端当前时间）
    QString state;
    qint64 ts = QDateTime::currentSecsSinceEpoch();
    const QString text = QString::fromUtf8(payload).trimmed();
    if (text.startsWith(QLatin1Char('{'))) {
        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        if (doc.isObject()) {
            const QJsonObject obj = doc.object();
            state = obj.value(QStringLiteral("state")).toString().trimmed();
            const QJsonValue tsVal = obj.value(QStringLiteral("ts"));
            if (tsVal.isDouble())
                ts = static_cast<qint64>(tsVal.toDouble());
        }
    } else {
        state = text;
    }
    state = state.toLower();

    // 只认三种硬件状态：ok 正常 / finger_off 手指脱落（未佩戴）/ sensor_fault 传感器故障
    static const QStringList allowed = {QStringLiteral("ok"), QStringLiteral("finger_off"),
                                        QStringLiteral("sensor_fault")};
    if (!allowed.contains(state)) {
        qWarning().noquote() << QStringLiteral("[硬件状态] 设备=%1 状态无法识别：%2")
                                    .arg(deviceId, text.left(50));
        return;
    }

    QString dbError;
    if (!m_db->setDeviceHwState(deviceId, state, ts, &dbError)) {
        qWarning().noquote() << QStringLiteral("[硬件状态] 写入失败：%1").arg(dbError);
        return;
    }
    const QString stateText = state == QLatin1String("ok") ? QStringLiteral("ok（正常）")
                              : state == QLatin1String("finger_off") ? QStringLiteral("finger_off（未佩戴）")
                                                                     : QStringLiteral("sensor_fault（传感器故障）");
    qInfo().noquote() << QStringLiteral("[硬件状态] 设备=%1 状态=%2").arg(deviceId, stateText);
}
