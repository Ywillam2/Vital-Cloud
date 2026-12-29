#pragma once

#include <QObject>
#include <QTimer>

#include "appconfig.h"

class DatabaseManager;

// 数据维护：定期清理过期的原始记录（vital_record）和拒收留底（vital_reject），
// 防止这两张“只增不减”的表无限增长。小时汇总 vital_hourly 不清理（量很小）。
class MaintenanceService : public QObject
{
    Q_OBJECT
public:
    MaintenanceService(DatabaseManager *database, const RetentionConfig &config, QObject *parent = nullptr);

    void start();
    void stop();

public slots:
    void cleanupNow();

private:
    DatabaseManager *m_database = nullptr;
    RetentionConfig m_config;
    QTimer m_timer;
};
