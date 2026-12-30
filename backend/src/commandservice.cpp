#include "commandservice.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QStringList>
#include <QTimer>
#include <QUuid>

#include "databasemanager.h"
#include "mqttservice.h"

CommandService::CommandService(DatabaseManager *db, MqttService *mqtt, const CommandConfig &config,
                               QObject *parent)
    : QObject(parent), m_db(db), m_mqtt(mqtt), m_config(config)
{
}

bool CommandService::submit(const QString &deviceId, const QString &type, const QUrlQuery &query,
                            QJsonObject &out, int &httpStatus, QString *error)
{
    auto fail = [&httpStatus, error](int code, const QString &message) {
        httpStatus = code;
        if (error)
            *error = message;
        return false;
    };

    if (!m_config.enabled)
        return fail(400, QStringLiteral("云端指令服务未启用（config.json 的 command.enabled=false）"));
    if (deviceId.isEmpty())
        return fail(400, QStringLiteral("缺少 device 参数，例如 POST /api/cmd?device=device001&type=ping"));
    if (type.isEmpty())
        return fail(400, QStringLiteral("缺少 type 参数（支持 set_interval / report_now / ping）"));

    // 1) 白名单 + 参数校验（云端先拦一道，设备收到后还会再校验）
    //    白名单只有三种：set_interval（改上报间隔）、report_now（立刻采一次并上报）、ping（探活 + 回报状态）
    QJsonObject params;
    if (type == QLatin1String("set_interval")) {
        const QString intervalText =
            query.queryItemValue(QStringLiteral("interval"), QUrl::FullyDecoded).trimmed();
        bool ok = false;
        const int interval = intervalText.toInt(&ok);
        if (intervalText.isEmpty() || !ok || interval < 1 || interval > 3600)
            return fail(400, QStringLiteral("set_interval 需要 interval 参数，取值 1~3600 的整数（秒）"));
        params.insert(QStringLiteral("interval"), interval);
    } else if (type == QLatin1String("report_now") || type == QLatin1String("ping")) {
        // 这两条没有参数
    } else {
        return fail(400, QStringLiteral("不支持的指令类型：%1（支持 set_interval / report_now / ping）").arg(type));
    }

    // 2) 设备必须已登记过（收到过至少一条数据）
    bool exists = false;
    QString dbError;
    if (!m_db->deviceExists(deviceId, exists, &dbError))
        return fail(500, QStringLiteral("数据库查询失败：") + dbError);
    if (!exists)
        return fail(404, QStringLiteral("设备 %1 不存在（先让设备上报一条数据再下发指令）").arg(deviceId));

    // 3) 生成 cmdId、写库（status=sent，sent_at=NOW(3)）
    const QString cmdId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const qint64 issuedAt = QDateTime::currentSecsSinceEpoch();
    // 设备按自己的时钟判断过期；设备时钟与云端可能差几十秒（实测差过 ~26 秒），
    // 所以在“等回执超时 timeoutSec”之外再宽限 60 秒，避免刚下发就被设备判“已过期”
    const qint64 expireAt = issuedAt + m_config.timeoutSec + 60;
    const QString paramsJson = params.isEmpty()
                                   ? QString()
                                   : QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
    if (!m_db->insertCommand(cmdId, deviceId, type, paramsJson, &dbError))
        return fail(500, QStringLiteral("写入指令记录失败：") + dbError);

    // 4) 发布到 cmd/{deviceId}/req（QoS 1，不 retain：retain 会让设备一重连就收到旧指令）
    QJsonObject payload;
    payload.insert(QStringLiteral("cmdId"), cmdId);
    payload.insert(QStringLiteral("type"), type);
    payload.insert(QStringLiteral("params"), params);
    payload.insert(QStringLiteral("issuedAt"), issuedAt);
    payload.insert(QStringLiteral("expireAt"), expireAt);
    const QString topic = QStringLiteral("cmd/%1/req").arg(deviceId);
    if (!m_mqtt->publish(topic, QJsonDocument(payload).toJson(QJsonDocument::Compact), 1)) {
        // 发不出去：记成 failed，再告诉 HTTP 层
        m_db->applyCommandAck(cmdId, false, QStringLiteral("MQTT 未连接，指令未发出"), &dbError);
        return fail(500, QStringLiteral("MQTT 未连接，指令未发出（这条指令已记为 failed）"));
    }

    // 5) 超时计时器：timeoutSec 秒后检查一次，仍是 sent 就标 timeout
    QTimer::singleShot(m_config.timeoutSec * 1000, this, [this, cmdId]() { onTimeout(cmdId); });

    // 6) 回给 HTTP 层
    out = QJsonObject();
    out.insert(QStringLiteral("cmdId"), cmdId);
    out.insert(QStringLiteral("deviceId"), deviceId);
    out.insert(QStringLiteral("type"), type);
    out.insert(QStringLiteral("params"), params);
    out.insert(QStringLiteral("status"), QStringLiteral("sent"));
    out.insert(QStringLiteral("statusText"), QStringLiteral("已下发，等待设备回执"));
    out.insert(QStringLiteral("issuedAt"), issuedAt);
    out.insert(QStringLiteral("expireAt"), expireAt);

    qInfo().noquote() << QStringLiteral("[指令] 已下发 cmdId=%1 设备=%2 类型=%3%4")
                             .arg(cmdId, deviceId, type,
                                  params.isEmpty()
                                      ? QString()
                                      : QStringLiteral(" 参数=%1").arg(paramsJson));
    return true;
}

void CommandService::handleAckMessage(const QString &topic, const QByteArray &payload)
{
    // 只认 cmd/{deviceId}/ack
    const QStringList parts = topic.split(QLatin1Char('/'));
    if (parts.size() != 3 || parts.at(0) != QLatin1String("cmd") || parts.at(2) != QLatin1String("ack"))
        return;
    const QString deviceId = parts.at(1);

    const QJsonDocument doc = QJsonDocument::fromJson(payload);
    if (!doc.isObject()) {
        qWarning().noquote() << QStringLiteral("[指令回执] 设备=%1 回执不是合法 JSON 对象，忽略：%2")
                                    .arg(deviceId, QString::fromUtf8(payload.left(120)));
        return;
    }
    const QJsonObject obj = doc.object();
    const QString cmdId = obj.value(QStringLiteral("cmdId")).toString().trimmed();
    if (cmdId.isEmpty()) {
        qWarning().noquote() << QStringLiteral("[指令回执] 设备=%1 回执缺 cmdId，忽略：%2")
                                    .arg(deviceId, QString::fromUtf8(payload.left(120)));
        return;
    }

    const QString status = obj.value(QStringLiteral("status")).toString().trimmed().toLower();
    bool ok = false;
    if (status == QLatin1String("ok")) {
        ok = true;
    } else if (status != QLatin1String("failed")) {
        qWarning().noquote() << QStringLiteral("[指令回执] 设备=%1 cmdId=%2 的 status 无法识别（%3），忽略")
                                    .arg(deviceId, cmdId, status);
        return;
    }

    // 先确认指令存在（不存在的 cmdId 直接忽略，避免野回执）
    QString currentStatus;
    bool found = false;
    QString dbError;
    if (!m_db->queryCommandStatus(cmdId, currentStatus, found, &dbError)) {
        qWarning().noquote() << QStringLiteral("[指令回执] 查询指令状态失败：%1").arg(dbError);
        return;
    }
    if (!found) {
        qWarning().noquote() << QStringLiteral("[指令回执] 设备=%1 回执的 cmdId=%2 不存在，忽略")
                                    .arg(deviceId, cmdId);
        return;
    }

    const QString detail = obj.value(QStringLiteral("detail")).toString().trimmed();
    if (!m_db->applyCommandAck(cmdId, ok, detail, &dbError)) {
        qWarning().noquote() << QStringLiteral("[指令回执] 写入回执失败：%1").arg(dbError);
        return;
    }
    qInfo().noquote() << QStringLiteral("[指令回执] 设备=%1 cmdId=%2 结果=%3 原状态=%4%5")
                             .arg(deviceId, cmdId,
                                  ok ? QStringLiteral("ok") : QStringLiteral("failed"), currentStatus,
                                  detail.isEmpty() ? QString() : QStringLiteral(" 说明=%1").arg(detail));
}

void CommandService::onTimeout(const QString &cmdId)
{
    QString status;
    bool found = false;
    QString dbError;
    if (!m_db->queryCommandStatus(cmdId, status, found, &dbError)) {
        qWarning().noquote() << QStringLiteral("[指令超时] 查询指令状态失败：%1").arg(dbError);
        return;
    }
    if (!found || status != QLatin1String("sent"))
        return;   // 已经回过执（acked / failed），或已经被标过 timeout

    const QString reason = QStringLiteral("超时：%1 秒内未收到设备回执").arg(m_config.timeoutSec);
    if (!m_db->applyCommandTimeout(cmdId, reason, &dbError)) {
        qWarning().noquote() << QStringLiteral("[指令超时] 写库失败：%1").arg(dbError);
        return;
    }
    qWarning().noquote() << QStringLiteral("[指令超时] cmdId=%1 已 %2 秒未收到设备回执，标记 timeout")
                                .arg(cmdId).arg(m_config.timeoutSec);
}
