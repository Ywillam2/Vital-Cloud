#pragma once

#include <QObject>
#include <QString>

#include "alertevent.h"
#include "appconfig.h"

class MqttService;

// 通知调度：把预警事件按 alert.notifyTopic 模板（如 alert/{deviceId}/notify）发布到 MQTT。
// 以后要加短信 / App 推送等通道，就在这里多一条出口即可。
class AlertNotifier : public QObject
{
    Q_OBJECT
public:
    AlertNotifier(MqttService *mqtt, const AlertConfig &config, QObject *parent = nullptr);

public slots:
    void onAlertRaised(const AlertEvent &event);

private:
    QString topicFor(const QString &deviceId) const;

    MqttService *m_mqtt = nullptr;
    AlertConfig m_config;
};
