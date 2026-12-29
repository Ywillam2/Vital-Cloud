#include "alertnotifier.h"

#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>

#include "mqttservice.h"

AlertNotifier::AlertNotifier(MqttService *mqtt, const AlertConfig &config, QObject *parent)
    : QObject(parent), m_mqtt(mqtt), m_config(config)
{
}

QString AlertNotifier::topicFor(const QString &deviceId) const
{
    QString topic = m_config.notifyTopic;
    topic.replace(QLatin1String("{deviceId}"), deviceId);
    return topic;
}

void AlertNotifier::onAlertRaised(const AlertEvent &event)
{
    QJsonObject payload;
    payload.insert(QStringLiteral("alertId"), event.id);
    payload.insert(QStringLiteral("deviceId"), event.deviceId);
    payload.insert(QStringLiteral("ts"), event.ts);
    payload.insert(QStringLiteral("alertType"), event.alertType);
    payload.insert(QStringLiteral("metric"), event.metric);
    payload.insert(QStringLiteral("direction"), event.direction);
    payload.insert(QStringLiteral("level"), event.level);
    payload.insert(QStringLiteral("levelText"), alertLevelText(event.level));
    payload.insert(QStringLiteral("value"), event.value);
    payload.insert(QStringLiteral("threshold"), event.threshold);
    payload.insert(QStringLiteral("baselineCenter"), event.baselineCenter);
    payload.insert(QStringLiteral("baselineSpread"), event.baselineSpread);
    payload.insert(QStringLiteral("personalized"), event.personalized);
    payload.insert(QStringLiteral("consecutiveCount"), event.consecutiveCount);
    payload.insert(QStringLiteral("message"), event.message);
    if (!event.triggerRule.isEmpty()) {   // v0.7 联合判定才有这几个字段
        payload.insert(QStringLiteral("triggerRule"), event.triggerRule);
        payload.insert(QStringLiteral("riskScore"), event.riskScore);
        payload.insert(QStringLiteral("zScore"), event.zScore);
        payload.insert(QStringLiteral("volRatio"), event.volRatio);
    }

    const QString topic = topicFor(event.deviceId);
    const QByteArray json = QJsonDocument(payload).toJson(QJsonDocument::Compact);

    if (m_mqtt->publish(topic, json, 1)) {
        qInfo().noquote() << QStringLiteral("[通知] 预警已发布到主题 %1（alertId=%2）")
                                 .arg(topic).arg(event.id);
    } else {
        qWarning().noquote() << QStringLiteral("[通知] 预警发布失败（Broker 未连接？）alertId=%1 已存库，可在 /api/alerts 查看")
                                    .arg(event.id);
    }
}
