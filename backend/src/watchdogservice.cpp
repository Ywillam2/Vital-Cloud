#include "watchdogservice.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include "databasemanager.h"

WatchdogService::WatchdogService(DatabaseManager *db, int timeoutSec, int checkIntervalSec, QObject *parent)
    : QObject(parent), m_db(db), m_timeoutSec(timeoutSec)
{
    m_timer.setInterval(checkIntervalSec * 1000);
    connect(&m_timer, &QTimer::timeout, this, &WatchdogService::check);
}

void WatchdogService::start()
{
    check();   // 启动时先扫一遍（程序停了一阵、设备早没数据了也能马上报出来）
    m_timer.start();
}

void WatchdogService::stop()
{
    m_timer.stop();
}

void WatchdogService::check()
{
    QJsonArray rows;
    QString error;
    // 只关心 stale（dataAgeSec > m_timeoutSec）；onlineWindowSec 这里传什么不影响 stale
    if (!m_db->queryDevices(m_timeoutSec, m_timeoutSec, rows, &error)) {
        qWarning().noquote() << QStringLiteral("[看门狗] 查询设备状态失败：%1").arg(error);
        return;
    }

    QSet<QString> nowStale;
    for (const QJsonValue &value : rows) {
        const QJsonObject o = value.toObject();
        if (!o.value(QStringLiteral("stale")).toBool())
            continue;
        const QString deviceId = o.value(QStringLiteral("deviceId")).toString();
        nowStale.insert(deviceId);
        if (!m_staleDevices.contains(deviceId)) {
            qWarning().noquote()
                << QStringLiteral("[看门狗] 设备=%1 已 %2 秒没有有效数据（阈值 %3 秒），判失联，请检修")
                       .arg(deviceId)
                       .arg(o.value(QStringLiteral("dataAgeSec")).toInteger())
                       .arg(m_timeoutSec);
        }
    }
    for (const QString &deviceId : m_staleDevices) {
        if (!nowStale.contains(deviceId))
            qInfo().noquote() << QStringLiteral("[看门狗] 设备=%1 数据已恢复").arg(deviceId);
    }
    m_staleDevices = nowStale;
}
