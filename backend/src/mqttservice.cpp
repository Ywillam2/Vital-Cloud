#include "mqttservice.h"

#include <QDebug>
#include <QMqttSubscription>
#include <QMqttTopicFilter>

namespace {

QString errorText(QMqttClient::ClientError error)
{
    switch (error) {
    case QMqttClient::NoError:                 return QStringLiteral("无错误");
    case QMqttClient::InvalidProtocolVersion:  return QStringLiteral("MQTT 协议版本不被 Broker 接受");
    case QMqttClient::IdRejected:              return QStringLiteral("ClientId 被 Broker 拒绝");
    case QMqttClient::ServerUnavailable:       return QStringLiteral("Broker 不可用");
    case QMqttClient::BadUsernameOrPassword:   return QStringLiteral("用户名或密码错误");
    case QMqttClient::NotAuthorized:           return QStringLiteral("未授权（检查账号与 ACL 权限）");
    case QMqttClient::TransportInvalid:        return QStringLiteral("网络传输错误（地址或端口不可达）");
    case QMqttClient::ProtocolViolation:       return QStringLiteral("协议违规");
    case QMqttClient::UnknownError:            return QStringLiteral("未知错误");
    case QMqttClient::Mqtt5SpecificError:      return QStringLiteral("MQTT5 特定错误");
    }
    return QStringLiteral("未知错误");
}

} // namespace

MqttService::MqttService(const MqttConfig &config, QObject *parent)
    : QObject(parent), m_config(config)
{
    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(5000);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &MqttService::reconnectNow);
}

MqttService::~MqttService()
{
    stop();
}

void MqttService::start()
{
    m_stopping = false;

    if (!m_client) {
        m_client = new QMqttClient(this);
        connect(m_client, &QMqttClient::connected, this, &MqttService::onConnected);
        connect(m_client, &QMqttClient::messageReceived, this, &MqttService::onMessageReceived);
        connect(m_client, &QMqttClient::errorChanged, this, &MqttService::onErrorChanged);
        // 无论是连接被拒、网络断开还是重连失败，最终状态都会回到 Disconnected → 统一在这里安排重连
        connect(m_client, &QMqttClient::stateChanged, this, [this](QMqttClient::ClientState state) {
            if (state == QMqttClient::Disconnected)
                scheduleReconnect();
        });
        connect(m_client, &QMqttClient::disconnected, this, [this]() {
            if (!m_stopping)
                qWarning().noquote() << QStringLiteral("[MQTT] 与 Broker 的连接已断开");
        });
    }

    m_client->setHostname(m_config.host);
    m_client->setPort(static_cast<quint16>(m_config.port));
    m_client->setClientId(m_config.clientId);
    m_client->setKeepAlive(static_cast<quint16>(m_config.keepAliveSec));
    if (!m_config.username.isEmpty()) {
        m_client->setUsername(m_config.username);
        m_client->setPassword(m_config.password);
    }

    m_reconnectAttempts = 0;
    qInfo().noquote() << QStringLiteral("[MQTT] 正在连接 %1:%2 ...").arg(m_config.host).arg(m_config.port);
    m_client->connectToHost();
}

void MqttService::stop()
{
    m_stopping = true;
    m_reconnectTimer.stop();
    if (m_client && m_client->state() != QMqttClient::Disconnected)
        m_client->disconnectFromHost();
}

bool MqttService::publish(const QString &topic, const QByteArray &payload, int qos)
{
    if (!m_client || m_client->state() != QMqttClient::Connected)
        return false;
    const qint32 id = m_client->publish(QMqttTopicName(topic), payload,
                                        static_cast<quint8>(qBound(0, qos, 2)));
    return id != -1;   // QMqttClient 发送失败时返回 -1
}

void MqttService::onConnected()
{
    m_reconnectAttempts = 0;
    qInfo().noquote() << QStringLiteral("[MQTT] 已连接到 Broker");

    // 重连后旧的订阅对象还挂在 QMqttClient 下（Qt 只在客户端析构时才删它），先手动释放，
    // 否则每次断线重连都会多留若干个订阅对象和信号连接
    for (const QPointer<QMqttSubscription> &old : m_subscriptions) {
        if (!old.isNull())
            delete old.data();
    }
    m_subscriptions.clear();

    // 订阅 1：上行生理数据（默认 vital/+/up）；订阅 2：设备在线状态（默认 vital/+/status，LWT 遗嘱）
    // 订阅 3：指令回执（默认 cmd/+/ack，v0.9）；订阅 4：设备硬件状态（默认 vital/+/quality，v0.9）
    QStringList filters;
    filters << m_config.topicFilter;
    if (!m_config.statusFilter.isEmpty() && m_config.statusFilter != m_config.topicFilter)
        filters << m_config.statusFilter;
    if (!m_config.ackFilter.isEmpty() && !filters.contains(m_config.ackFilter))
        filters << m_config.ackFilter;
    if (!m_config.qualityFilter.isEmpty() && !filters.contains(m_config.qualityFilter))
        filters << m_config.qualityFilter;

    for (const QString &filter : filters) {
        QMqttSubscription *subscription =
            m_client->subscribe(QMqttTopicFilter(filter), static_cast<quint8>(m_config.qos));
        if (!subscription) {
            qWarning().noquote() << QStringLiteral("[MQTT] 订阅请求发送失败：%1").arg(filter);
            continue;
        }
        m_subscriptions.append(subscription);

        // 订阅是异步生效的，Broker 回了 SUBACK 才算真正订上
        connect(subscription, &QMqttSubscription::stateChanged, this,
                [this, filter](QMqttSubscription::SubscriptionState state) {
                    if (state == QMqttSubscription::Subscribed) {
                        qInfo().noquote() << QStringLiteral("[MQTT] 订阅成功：%1（QoS %2）")
                                                 .arg(filter).arg(m_config.qos);
                    } else if (state == QMqttSubscription::Error) {
                        qWarning().noquote() << QStringLiteral("[MQTT] 订阅被 Broker 拒绝：%1（检查账号 ACL 是否有 read 权限）")
                                                    .arg(filter);
                    }
                });
    }
}

void MqttService::onMessageReceived(const QByteArray &message, const QMqttTopicName &topic)
{
    emit messageReceived(topic.name(), message);
}

void MqttService::onErrorChanged(QMqttClient::ClientError error)
{
    if (error == QMqttClient::NoError)
        return;
    qWarning().noquote() << QStringLiteral("[MQTT] 错误：%1（代码 %2）")
                                .arg(errorText(error)).arg(static_cast<int>(error));
}

void MqttService::scheduleReconnect()
{
    if (m_stopping || m_reconnectTimer.isActive())
        return;
    qWarning().noquote() << QStringLiteral("[MQTT] 将在 5 秒后重连 %1:%2 ...")
                                .arg(m_config.host).arg(m_config.port);
    m_reconnectTimer.start();
}

void MqttService::reconnectNow()
{
    if (m_stopping || !m_client)
        return;
    if (m_client->state() != QMqttClient::Disconnected)
        return;
    ++m_reconnectAttempts;
    qInfo().noquote() << QStringLiteral("[MQTT] 第 %1 次重连 %2:%3 ...")
                             .arg(m_reconnectAttempts).arg(m_config.host).arg(m_config.port);
    m_client->connectToHost();
}
