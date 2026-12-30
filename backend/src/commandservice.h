#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QUrlQuery>

#include "appconfig.h"

class DatabaseManager;
class MqttService;

// v0.9 云端指令服务：客户端 POST /api/cmd → 校验 → 写 device_command（sent）
// → 发布 cmd/{deviceId}/req（QoS 1，不 retain）→ 等设备 cmd/{deviceId}/ack 回执
// → 更新为 acked / failed；timeoutSec 秒内没回执 → timeout。
// 指令状态：sent（已下发等回执）/ acked（设备确认）/ failed（设备拒绝或执行失败）/ timeout（超时未确认）
class CommandService : public QObject
{
    Q_OBJECT
public:
    CommandService(DatabaseManager *db, MqttService *mqtt, const CommandConfig &config,
                   QObject *parent = nullptr);

    // 由 HTTP 层调用：校验并下发一条指令。
    // 成功：返回 true，out 是这条指令的 JSON；失败：返回 false，error 是原因、httpStatus 是 HTTP 状态码。
    bool submit(const QString &deviceId, const QString &type, const QUrlQuery &query,
                QJsonObject &out, int &httpStatus, QString *error);

    // 由 main.cpp 的消息路由调用：只处理 cmd/{deviceId}/ack
    void handleAckMessage(const QString &topic, const QByteArray &payload);

private:
    void onTimeout(const QString &cmdId);

    DatabaseManager *m_db = nullptr;
    MqttService *m_mqtt = nullptr;
    CommandConfig m_config;
};
