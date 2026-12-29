// stub_database.cpp —— 顶替真实 DatabaseManager 的最小实现（只给回放 harness 链接用）
// 不连 MySQL：insertAlert 收集事件；其余方法返回 false / 不做事。
// 签名必须和 backend/src/databasemanager.h 一致（改了真实头文件这里也要跟着改）。

#include "stub_database.h"

#include "databasemanager.h"

std::vector<AlertEvent> g_recordedAlerts;
static qint64 g_nextAlertId = 0;

DatabaseManager::DatabaseManager(const MysqlConfig &config)
    : m_config(config)
{
}

DatabaseManager::~DatabaseManager() = default;

bool DatabaseManager::insertAlert(const AlertEvent &event, qint64 *idOut, QString *error)
{
    Q_UNUSED(error);
    AlertEvent e = event;
    e.id = ++g_nextAlertId;
    if (idOut)
        *idOut = e.id;
    g_recordedAlerts.push_back(e);
    return true;
}

// ---- 下面这些在回放 harness 里不会被调用（基线由 main.cpp 直接算好 rememberBaseline）----
bool DatabaseManager::queryDeviceIds(QStringList &, QString *) { return false; }

bool DatabaseManager::queryHourlySamples(const QString &, const QString &, qint64, QVector<double> &,
                                         qint64 &, qint64 &, QString *)
{
    return false;
}

bool DatabaseManager::queryMetricSamples(const QString &, const QString &, qint64, int, QVector<double> &,
                                         qint64 &, qint64 &, QString *)
{
    return false;
}

bool DatabaseManager::queryMetricSamplesWithTs(const QString &, const QString &, qint64, qint64, int, bool,
                                               QVector<qint64> &, QVector<double> &, QString *)
{
    return false;
}

bool DatabaseManager::upsertBaseline(const Baseline &, QString *) { return true; }
