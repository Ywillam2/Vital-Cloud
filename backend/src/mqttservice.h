#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <QMqttClient>
#include <QMqttSubscription>
#include <QMqttTopicName>

#include "appconfig.h"

// MQTT 接入层：连接 Broker、订阅上行主题、断线自动重连。
// 收到的每条消息通过 messageReceived 信号抛给上层的 IngestService。
class MqttService : public QObject
{
    Q_OBJECT
public:
    explicit MqttService(const MqttConfig &config, QObject *parent = nullptr);
    ~MqttService() override;

    void start();
    void stop();

    // 发布一条消息（预警通知等下行用）。未连接 Broker 时返回 false。
    bool publish(const QString &topic, const QByteArray &payload, int qos = 1);

signals:
    void messageReceived(const QString &topic, const QByteArray &payload);

private slots:
    void onConnected();
    void onMessageReceived(const QByteArray &message, const QMqttTopicName &topic);
    void onErrorChanged(QMqttClient::ClientError error);
    void reconnectNow();

private:
    void scheduleReconnect();

    MqttConfig m_config;
    QMqttClient *m_client = nullptr;
    QList<QPointer<QMqttSubscription>> m_subscriptions;   // 当前订阅（上行数据 + 状态），重连时手动释放旧的
    QTimer m_reconnectTimer;
    bool m_stopping = false;
    int m_reconnectAttempts = 0;
};
