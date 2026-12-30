#pragma once

#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

class DatabaseManager;

// v0.9 数据超时看门狗：每隔 checkIntervalSec 扫一遍设备表，
// 某设备超过 timeoutSec 秒没收到有效数据 → 判“失联 / 需检修”（stale）。
// 和 MQTT 遗嘱（LWT）互补：LWT 只看连接断没断，看门狗看的是“连着但没数据”。
// 注意：不在内存里给每台设备开 QTimer——进程一重启就丢；直接拿库里的 last_seen_at 和 NOW() 一减，
// 任何时刻都能算出来（/api/devices 的 dataAgeSec / stale 也是这个口径）。
class WatchdogService : public QObject
{
    Q_OBJECT
public:
    WatchdogService(DatabaseManager *db, int timeoutSec, int checkIntervalSec, QObject *parent = nullptr);

    void start();
    void stop();

private slots:
    void check();

private:
    DatabaseManager *m_db = nullptr;
    int m_timeoutSec = 30;
    QTimer m_timer;
    QSet<QString> m_staleDevices;   // 上一轮已判失联的设备：只在“刚失联 / 刚恢复”时打日志
};
