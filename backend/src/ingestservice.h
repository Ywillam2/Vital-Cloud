#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include "vitalrecord.h"

class DatabaseManager;

// 入库流程：解析报文 → 范围校验 → 写入 vital_record / vital_reject。
// 入库成功后发 recordStored 信号，预警引擎挂在它后面做动态阈值判定。
class IngestService : public QObject
{
    Q_OBJECT
public:
    struct Counters {
        quint64 received = 0;    // 收到的消息总数
        quint64 inserted = 0;    // 成功入库
        quint64 duplicate = 0;   // 重复报文（同设备同秒已存在），已忽略
        quint64 rejected = 0;    // 解析或校验不通过，写入 vital_reject
        quint64 failed = 0;      // 写库失败
    };

    explicit IngestService(DatabaseManager *db, QObject *parent = nullptr);

    const Counters &counters() const { return m_counters; }

signals:
    // 一条新记录成功写入 vital_record 后发出（重复/拒收不会发）
    void recordStored(const VitalRecord &record);

public slots:
    void handleMessage(const QString &topic, const QByteArray &payload);

private:
    void reject(const QString &deviceId, const QString &topic, const QByteArray &payload,
                const QString &reason);
    // 设备在线状态主题 vital/{deviceId}/status：载荷 online / offline（也接受 {"status":"online"}）
    void handleStatusMessage(const QString &topic, const QByteArray &payload);
    // v0.9 设备硬件状态主题 vital/{deviceId}/quality：{"state":"finger_off","ts":...}（也接受纯文本 state）
    void handleQualityMessage(const QString &topic, const QByteArray &payload);

    DatabaseManager *m_db = nullptr;
    Counters m_counters;
};
