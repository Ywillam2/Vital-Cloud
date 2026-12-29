#include "maintenanceservice.h"

#include <QDateTime>
#include <QDebug>

#include "databasemanager.h"

namespace {
constexpr int kBatchLimit = 5000;   // 单条 DELETE 最多删多少行（分段删，避免一次锁表太久）
constexpr int kMaxRounds = 50;      // 一轮清理最多删 kBatchLimit * kMaxRounds 行
} // namespace

MaintenanceService::MaintenanceService(DatabaseManager *database, const RetentionConfig &config,
                                       QObject *parent)
    : QObject(parent), m_database(database), m_config(config)
{
    m_timer.setInterval(m_config.checkIntervalSec * 1000);
    connect(&m_timer, &QTimer::timeout, this, &MaintenanceService::cleanupNow);
}

void MaintenanceService::start()
{
    cleanupNow();        // 启动时先清一次（没东西可删时不会打印）
    m_timer.start();
}

void MaintenanceService::stop()
{
    m_timer.stop();
}

void MaintenanceService::cleanupNow()
{
    if (!m_config.enabled)
        return;

    // ---------- 1) 清理过期的原始记录（按设备时间 ts 判断） ----------
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 cutoffTs = now - static_cast<qint64>(m_config.rawDays) * 86400;

    qint64 removedRecords = 0;
    for (int round = 0; round < kMaxRounds; ++round) {
        int deleted = 0;
        QString error;
        if (!m_database->deleteOldRecords(cutoffTs, kBatchLimit, &deleted, &error)) {
            qWarning().noquote() << QStringLiteral("[清理] 删除过期原始记录失败：%1").arg(error);
            break;
        }
        removedRecords += deleted;
        if (deleted < kBatchLimit)
            break;
    }
    if (removedRecords > 0) {
        qInfo().noquote() << QStringLiteral("[清理] 已删除 %1 天前的原始记录 %2 条")
                                 .arg(m_config.rawDays).arg(removedRecords);
    }

    // ---------- 2) 清理过期的拒收留底（按服务端时间 received_at 判断） ----------
    qint64 removedRejects = 0;
    for (int round = 0; round < kMaxRounds; ++round) {
        int deleted = 0;
        QString error;
        if (!m_database->deleteOldRejects(m_config.rejectDays, kBatchLimit, &deleted, &error)) {
            qWarning().noquote() << QStringLiteral("[清理] 删除过期拒收记录失败：%1").arg(error);
            break;
        }
        removedRejects += deleted;
        if (deleted < kBatchLimit)
            break;
    }
    if (removedRejects > 0) {
        qInfo().noquote() << QStringLiteral("[清理] 已删除 %1 天前的拒收记录 %2 条")
                                 .arg(m_config.rejectDays).arg(removedRejects);
    }
}
