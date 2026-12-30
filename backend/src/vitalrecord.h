#pragma once

#include <QByteArray>
#include <QString>

// 一条生理指标记录（由 MQTT 报文解析而来）
struct VitalRecord {
    QString deviceId;          // 来自主题 vital/{deviceId}/up
    QString msgId;             // 可选：设备侧消息编号，用于追溯/去重辅助
    qint64 ts = 0;             // 设备时间，Unix 秒（兼容毫秒自动换算）

    bool hasHr = false;        int hr = 0;        // 心率 bpm
    bool hasSpo2 = false;      int spo2 = 0;      // 血氧饱和度 %
    bool hasResp = false;      int resp = 0;      // 呼吸率 次/分
    bool hasTemp = false;      double temp = 0.0; // 体温 ℃
    QString activity;                             // 可选：still / walk / rest ...
    bool hasBattery = false;   int battery = 0;   // 可选：电量 %

    bool hasAnyVital() const { return hasHr || hasSpo2 || hasResp || hasTemp; }
};

// 从主题解析设备编号：只接受 vital/{deviceId}/up（deviceId 允许字母、数字、下划线、连字符，1~32 位）
// 不匹配返回空字符串。
QString deviceIdFromTopic(const QString &topic);

// 从状态主题解析设备编号：只接受 vital/{deviceId}/status（LWT 在线/离线状态）
QString deviceIdFromStatusTopic(const QString &topic);

// 从硬件状态主题解析设备编号：只接受 vital/{deviceId}/quality（v0.9 设备硬件状态）
QString deviceIdFromQualityTopic(const QString &topic);

// 解析 MQTT 报文（主题 + JSON 载荷）。
// 失败返回 false，error 说明原因（中文，可直接写入 vital_reject.reason）。
bool parseVitalMessage(const QString &topic, const QByteArray &payload, VitalRecord &out, QString &error);

// 业务范围校验：剔除明显伪迹/脏数据。
// 失败返回 false，error 说明哪个字段越界。
bool validateVitalRecord(const VitalRecord &record, qint64 nowSec, QString &error);
