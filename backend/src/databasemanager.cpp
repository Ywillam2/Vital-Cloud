#include "databasemanager.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>
#include <QVector>

namespace {

// 统一的查询列，保证 recordRowToJson 取得到列名
const QString kRecordColumns = QStringLiteral(
    "id, device_id, ts, hr, spo2, resp, temp, activity, battery, "
    "CAST(UNIX_TIMESTAMP(received_at) AS SIGNED) AS received_at");

QJsonValue nullableInt(const QVariant &v)
{
    return v.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(v.toInt());
}

QJsonValue nullableString(const QVariant &v)
{
    return v.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(v.toString());
}

QJsonValue nullableLongLong(const QVariant &v)
{
    return v.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(v.toLongLong());
}

// 一行 vital_record → 接口里的记录 JSON
QJsonObject recordRowToJson(const QSqlQuery &q)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), q.value(QStringLiteral("id")).toLongLong());
    o.insert(QStringLiteral("deviceId"), q.value(QStringLiteral("device_id")).toString());

    const qint64 ts = q.value(QStringLiteral("ts")).toLongLong();
    o.insert(QStringLiteral("ts"), ts);
    o.insert(QStringLiteral("tsText"),
             QDateTime::fromSecsSinceEpoch(ts).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));

    o.insert(QStringLiteral("hr"), nullableInt(q.value(QStringLiteral("hr"))));
    o.insert(QStringLiteral("spo2"), nullableInt(q.value(QStringLiteral("spo2"))));
    o.insert(QStringLiteral("resp"), nullableInt(q.value(QStringLiteral("resp"))));

    const QVariant temp = q.value(QStringLiteral("temp"));
    o.insert(QStringLiteral("temp"),
             temp.isNull() ? QJsonValue(QJsonValue::Null)
                           : QJsonValue(qRound(temp.toDouble() * 10.0) / 10.0));

    o.insert(QStringLiteral("activity"), nullableString(q.value(QStringLiteral("activity"))));
    o.insert(QStringLiteral("battery"), nullableInt(q.value(QStringLiteral("battery"))));
    o.insert(QStringLiteral("receivedAt"), q.value(QStringLiteral("received_at")).toLongLong());
    return o;
}

} // namespace

DatabaseManager::DatabaseManager(const MysqlConfig &config)
    : m_config(config)
{
}

DatabaseManager::~DatabaseManager()
{
    close();
}

bool DatabaseManager::open(QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };

    if (m_db.isValid() && m_db.isOpen())
        return true;
    resetConnection();   // 连过但已断开：清掉旧连接，重建同名连接

    const QString driver = m_config.driver.isEmpty() ? QStringLiteral("auto") : m_config.driver;
    const bool hasMysql = QSqlDatabase::isDriverAvailable(QStringLiteral("QMYSQL"));
    const bool hasOdbc = QSqlDatabase::isDriverAvailable(QStringLiteral("QODBC"));

    // 驱动选择说明：
    //   QMYSQL —— Qt 的 MySQL 原生驱动插件。Qt 官方 Windows 安装包默认不带它，
    //             需要自己编译插件（或使用别人编好的、版本和编译器完全一致的 dll）。
    //   QODBC  —— Qt 官方 Windows 安装包自带；再装一个 MySQL Connector/ODBC，即可连 MySQL。
    //   auto   —— 有 QMYSQL 就用 QMYSQL，否则自动走 QODBC。
    if (driver == QLatin1String("QMYSQL")) {
        if (!hasMysql) {
            return fail(QStringLiteral(
                "配置指定 mysql.driver=QMYSQL，但当前 Qt 没有 QMYSQL 驱动。\n"
                "  建议把 mysql.driver 改成 auto 或 QODBC：Qt 自带 QODBC 插件，配合 MySQL Connector/ODBC 就能连上 MySQL。"));
        }
        if (!openWithMysql(error))
            return false;
    } else if (driver == QLatin1String("QODBC")) {
        if (!hasOdbc)
            return fail(QStringLiteral("配置指定 mysql.driver=QODBC，但当前 Qt 没有 QODBC 驱动（当前可用驱动：%1）")
                            .arg(QSqlDatabase::drivers().join(QStringLiteral(", "))));
        if (!openWithOdbc(error))
            return false;
    } else {
        if (hasMysql) {
            QString mysqlError;
            if (openWithMysql(&mysqlError)) {
                // QMYSQL 连上了
            } else if (hasOdbc) {
                // QMYSQL 插件在、但加载或连接失败（缺依赖 dll、编译版本不匹配等）：再试 QODBC
                qWarning().noquote() << QStringLiteral("[数据库] QMYSQL 方式失败，改试 QODBC：%1").arg(mysqlError);
                if (!openWithOdbc(error))
                    return false;
            } else {
                return fail(mysqlError);
            }
        } else if (hasOdbc) {
            if (!openWithOdbc(error))
                return false;
        } else {
            return fail(QStringLiteral("找不到可用的数据库驱动（QMYSQL 与 QODBC 均不可用；当前可用驱动：%1）")
                            .arg(QSqlDatabase::drivers().join(QStringLiteral(", "))));
        }
    }

    if (!verifySchema(error)) {
        resetConnection();
        return false;
    }
    return true;
}

bool DatabaseManager::openWithMysql(QString *error)
{
    m_db = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), m_connectionName);
    m_db.setHostName(m_config.host);
    m_db.setPort(static_cast<quint16>(m_config.port));
    m_db.setDatabaseName(m_config.database);
    m_db.setUserName(m_config.username);
    m_db.setPassword(m_config.password);

    if (!m_db.open()) {
        const QString reason = m_db.lastError().text();
        resetConnection();
        if (error) {
            *error = QStringLiteral("用 QMYSQL 驱动连接 MySQL 失败（%1:%2，数据库 %3，用户 %4）：%5")
                         .arg(m_config.host).arg(m_config.port)
                         .arg(m_config.database, m_config.username, reason);
        }
        return false;
    }
    return true;
}

bool DatabaseManager::openWithOdbc(QString *error)
{
    // MySQL Connector/ODBC 安装后，ODBC 驱动名带版本号（如 "MySQL ODBC 8.0 Unicode Driver"）。
    // 候选：配置里指定的 mysql.odbcDriver 优先，然后从新到旧把 9.x / 8.x 都试一遍。
    QStringList candidateNames;
    if (!m_config.odbcDriver.trimmed().isEmpty())
        candidateNames << m_config.odbcDriver.trimmed();
    for (int minor = 9; minor >= 0; --minor)
        candidateNames << QStringLiteral("MySQL ODBC 9.%1 Unicode Driver").arg(minor);
    for (int minor = 9; minor >= 0; --minor)
        candidateNames << QStringLiteral("MySQL ODBC 8.%1 Unicode Driver").arg(minor);
    candidateNames << QStringLiteral("MySQL ODBC 8.0 ANSI Driver");

    // 驱动名不存在时 ODBC 管理器会立刻报 “Data source name not found”（SQLSTATE IM002），
    // 这种只是“这个候选名没装”，继续试下一个；其余错误才算真正的连接错误，记下来报给用户。
    QString realError;
    for (const QString &driverName : candidateNames) {
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QODBC"), m_connectionName);
        // 完整连接串（DSN-less 写法）：不依赖在“ODBC 数据源管理器”里手工建数据源
        m_db.setDatabaseName(QStringLiteral(
            "DRIVER={%1};SERVER=%2;PORT=%3;DATABASE=%4;USER=%5;PASSWORD=%6;")
            .arg(driverName, m_config.host).arg(m_config.port)
            .arg(m_config.database, m_config.username, m_config.password));
        if (m_db.open())
            return true;

        const QSqlError sqlError = m_db.lastError();
        if (sqlError.text().contains(QLatin1String("Driver not loaded"))) {
            // QODBC 插件本身都没加载起来，换多少个驱动名都没用，直接停
            realError = QStringLiteral("Qt 的 QODBC 插件加载失败（Qt 安装里缺 QODBC 驱动插件或其依赖）：%1")
                            .arg(sqlError.text());
            resetConnection();
            break;
        }
        const bool driverNameMissing =
            sqlError.nativeErrorCode().startsWith(QLatin1String("IM002"))
            || sqlError.text().contains(QLatin1String("Data source name not found"), Qt::CaseInsensitive);
        if (!driverNameMissing && realError.isEmpty())
            realError = QStringLiteral("驱动 [%1]：%2").arg(driverName, sqlError.text());
        resetConnection();
    }

    if (error) {
        *error = QStringLiteral(
            "走 ODBC 方式连接 MySQL 失败。请依次检查：\n"
            "  1) 是否装了 MySQL Connector/ODBC（MySQL Installer → Add → Applications → MySQL Connector/ODBC，64 位）；\n"
            "  2) MySQL 服务是否在运行（服务名一般叫 MySQL80）；\n"
            "  3) config.json 里 mysql 的主机、端口、账号、密码是否正确。\n"
            "  具体错误：%1")
            .arg(realError.isEmpty()
                     ? QStringLiteral("所有候选 ODBC 驱动名都没找到（可能没装 MySQL Connector/ODBC；"
                                      "也可在 config.json 的 mysql.odbcDriver 里填 ODBC 数据源管理器里看到的驱动全名）")
                     : realError);
    }
    return false;
}

bool DatabaseManager::verifySchema(QString *error)
{
    // 只做存在性检查：确认建表脚本跑过（不修改表结构）
    QSqlQuery check(m_db);
    const bool execOk = check.exec(QStringLiteral(
        "SELECT COUNT(*) FROM information_schema.tables "
        "WHERE table_schema = DATABASE() "
        "AND table_name IN ('device', 'vital_record', 'vital_reject', 'alert_event', "
        "'device_baseline', 'vital_hourly', 'vital_daily', 'device_command')"));
    if (!execOk) {
        noteSqlError(check.lastError());
        if (error) {
            *error = QStringLiteral("连接 MySQL 成功，但检查数据表时出错：%1")
                         .arg(check.lastError().text());
        }
        return false;
    }
    check.next();
    if (check.value(0).toInt() < 8) {
        if (error) {
            *error = QStringLiteral("数据库 %1 里缺少数据表（应有 device、vital_record、vital_reject、alert_event、"
                                    "device_baseline、vital_hourly、vital_daily、device_command 八张表）。\n"
                                    "  全新安装：执行 sql/schema.sql；从旧版本升级：依次执行 sql/upgrade_v0.2.sql、"
                                    "sql/upgrade_v0.3.sql、sql/upgrade_v0.4.sql、sql/upgrade_v0.5.sql、"
                                    "sql/upgrade_v0.7.sql、sql/upgrade_v0.9.sql（脚本都可重复执行，不会删已有数据）。")
                         .arg(m_config.database);
        }
        return false;
    }

    // v0.9：device 表要有硬件状态三列（来自 upgrade_v0.9.sql）
    QSqlQuery colCheck(m_db);
    const bool colExecOk = colCheck.exec(QStringLiteral(
        "SELECT COUNT(*) FROM information_schema.columns "
        "WHERE table_schema = DATABASE() AND table_name = 'device' "
        "AND column_name IN ('hw_state', 'hw_state_ts', 'hw_state_at')"));
    if (!colExecOk) {
        noteSqlError(colCheck.lastError());
        if (error)
            *error = QStringLiteral("检查 device 表列时出错：%1").arg(colCheck.lastError().text());
        return false;
    }
    colCheck.next();
    if (colCheck.value(0).toInt() < 3) {
        if (error) {
            *error = QStringLiteral("数据库 %1 的 device 表缺少 hw_state / hw_state_ts / hw_state_at 三列（v0.9）。\n"
                                    "  请执行 sql/upgrade_v0.9.sql（可重复执行，不会删已有数据）。")
                         .arg(m_config.database);
        }
        return false;
    }
    return true;
}

void DatabaseManager::resetConnection()
{
    if (m_db.isValid() && m_db.isOpen())
        m_db.close();
    m_db = QSqlDatabase();
    // 即使驱动都没加载成功（isValid 为 false），addDatabase 也可能已经把连接名登记进去了，这里按名字清掉
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

void DatabaseManager::close()
{
    resetConnection();
}

bool DatabaseManager::isOpen() const
{
    return m_db.isValid() && m_db.isOpen();
}

bool DatabaseManager::ensureOpen(QString *error)
{
    if (m_needsReopen) {
        // 上一次操作报了连接级错误（MySQL 重启、网络闪断等）：清掉旧连接重新连
        m_needsReopen = false;
        resetConnection();
    }
    if (isOpen())
        return true;
    return open(error);
}

void DatabaseManager::noteSqlError(const QSqlError &e)
{
    if (m_needsReopen)
        return;
    const QString text = e.text();
    const bool connectionLevel = e.type() == QSqlError::ConnectionError
                                 || e.nativeErrorCode().startsWith(QLatin1String("08"))   // ODBC: SQLSTATE 08xxx = 连接异常
                                 || text.contains(QLatin1String("gone away"), Qt::CaseInsensitive)
                                 || text.contains(QLatin1String("Lost connection"), Qt::CaseInsensitive);
    if (connectionLevel)
        m_needsReopen = true;   // 不在这里立刻重连：调用方的 QSqlQuery 还没析构，下次 ensureOpen() 时再重建
}

void DatabaseManager::processError(const QSqlError &e, QString *out)
{
    noteSqlError(e);
    if (out)
        *out = e.text();
}

DatabaseManager::InsertResult DatabaseManager::insertVitalRecord(const VitalRecord &record,
                                                                  const QString &rawJson,
                                                                  QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return InsertResult::Error;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT IGNORE INTO vital_record "
            "(device_id, ts, hr, spo2, resp, temp, activity, battery, raw_json) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
        processError(q.lastError(), error);
        return InsertResult::Error;
    }
    q.addBindValue(record.deviceId);
    q.addBindValue(record.ts);
    q.addBindValue(record.hasHr ? QVariant(record.hr) : QVariant());
    q.addBindValue(record.hasSpo2 ? QVariant(record.spo2) : QVariant());
    q.addBindValue(record.hasResp ? QVariant(record.resp) : QVariant());
    q.addBindValue(record.hasTemp ? QVariant(record.temp) : QVariant());
    q.addBindValue(record.activity.isEmpty() ? QVariant() : QVariant(record.activity));
    q.addBindValue(record.hasBattery ? QVariant(record.battery) : QVariant());
    q.addBindValue(rawJson);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return InsertResult::Error;
    }
    // INSERT IGNORE 命中唯一键 uk_device_ts 时不报错，只是影响行数为 0
    if (q.numRowsAffected() == 0)
        return InsertResult::Duplicate;
    return InsertResult::Inserted;
}

bool DatabaseManager::insertReject(const QString &deviceId, const QString &topic,
                                   const QByteArray &payload, const QString &reason, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QString payloadText = QString::fromUtf8(payload);
    if (payloadText.size() > 4000)
        payloadText.truncate(4000);

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO vital_reject (device_id, topic, payload, reason) VALUES (?, ?, ?, ?)"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId.isEmpty() ? QVariant() : QVariant(deviceId));
    q.addBindValue(topic.left(128));
    q.addBindValue(payloadText);
    q.addBindValue(reason.left(255));

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::touchDevice(const QString &deviceId, qint64 ts, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    // 第一次收到该设备的数据就自动登记；之后只刷新最近活跃时间
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO device (device_id, last_seen_ts, last_seen_at) VALUES (?, ?, NOW()) "
            "ON DUPLICATE KEY UPDATE "
            "last_seen_ts = GREATEST(COALESCE(last_seen_ts, 0), ?), last_seen_at = NOW()"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(ts);
    q.addBindValue(ts);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::queryDevices(int onlineWindowSec, int dataTimeoutSec, QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    // online 优先用设备状态主题（LWT）上报的 online 列；设备从没上报过状态（online IS NULL）时
    // 退回“最近 onlineWindowSec 秒内有数据就算在线”的旧判断
    // v0.9：hw_state* 来自独立主题 vital/{id}/quality；stale 是“最近 dataTimeoutSec 秒没有有效数据”
    //（看门狗口径，和 LWT 的 online 是两回事：连着但不发数据也会 stale）
    if (!q.prepare(QStringLiteral(
            "SELECT device_id, display_name, last_seen_ts, "
            "  CAST(UNIX_TIMESTAMP(last_seen_at) AS SIGNED) AS last_seen_at, "
            "  CAST(UNIX_TIMESTAMP(status_updated_at) AS SIGNED) AS status_updated_at, "
            "  COALESCE(online, (last_seen_at IS NOT NULL AND TIMESTAMPDIFF(SECOND, last_seen_at, NOW()) <= ?)) AS is_online, "
            "  hw_state, hw_state_ts, "
            "  CAST(UNIX_TIMESTAMP(hw_state_at) AS SIGNED) AS hw_state_at, "
            "  TIMESTAMPDIFF(SECOND, last_seen_at, NOW()) AS data_age_sec, "
            "  (SELECT MAX(a.level) FROM alert_event a "
            "    WHERE a.device_id = device.device_id AND a.acknowledged = 0) AS max_unacked_level "
            "FROM device ORDER BY device_id"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(onlineWindowSec);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    while (q.next()) {
        QJsonObject o;
        o.insert(QStringLiteral("deviceId"), q.value(QStringLiteral("device_id")).toString());
        o.insert(QStringLiteral("displayName"), nullableString(q.value(QStringLiteral("display_name"))));
        o.insert(QStringLiteral("lastSeenTs"), nullableLongLong(q.value(QStringLiteral("last_seen_ts"))));
        o.insert(QStringLiteral("lastSeenAt"), nullableLongLong(q.value(QStringLiteral("last_seen_at"))));
        o.insert(QStringLiteral("statusUpdatedAt"), nullableLongLong(q.value(QStringLiteral("status_updated_at"))));
        o.insert(QStringLiteral("online"), q.value(QStringLiteral("is_online")).toInt() == 1);
        o.insert(QStringLiteral("hwState"), nullableString(q.value(QStringLiteral("hw_state"))));
        o.insert(QStringLiteral("hwStateTs"), nullableLongLong(q.value(QStringLiteral("hw_state_ts"))));
        o.insert(QStringLiteral("hwStateAt"), nullableLongLong(q.value(QStringLiteral("hw_state_at"))));
        const QVariant age = q.value(QStringLiteral("data_age_sec"));
        o.insert(QStringLiteral("dataAgeSec"), nullableLongLong(age));
        // v0.91 看门狗豁免：设备明确报了“未佩戴（finger_off）”→ 没数据是正常的，不算失联
        const QVariant hwStateValue = q.value(QStringLiteral("hw_state"));
        const bool fingerOff =
            !hwStateValue.isNull() && hwStateValue.toString() == QLatin1String("finger_off");
        o.insert(QStringLiteral("stale"),
                 !fingerOff && !age.isNull() && age.toLongLong() > static_cast<qint64>(dataTimeoutSec));

        // v0.9 三档健康状态（健康 / 警告 / 危险）：由该设备“未确认”预警的最高等级派生，
        // 不新造判据——警告和危险本来就是 AlertEngine 用个体基线 + 最近数据判出来的。
        //   3 级（严重）→ danger 危险；1/2 级（提示/警告）→ warning 警告；没有未确认预警 → healthy 健康
        const QVariant maxUnacked = q.value(QStringLiteral("max_unacked_level"));
        QString health = QStringLiteral("healthy");
        if (!maxUnacked.isNull())
            health = maxUnacked.toInt() >= 3 ? QStringLiteral("danger") : QStringLiteral("warning");
        o.insert(QStringLiteral("health"), health);
        o.insert(QStringLiteral("healthText"),
                 health == QLatin1String("danger")
                     ? QStringLiteral("危险")
                     : (health == QLatin1String("warning") ? QStringLiteral("警告") : QStringLiteral("健康")));
        rows.append(o);
    }
    return true;
}

bool DatabaseManager::queryLatest(const QString &deviceId, QJsonObject &recordJson, bool &found,
                                  QString *error)
{
    found = false;
    recordJson = QJsonObject();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT %1 FROM vital_record WHERE device_id = ? "
                                  "ORDER BY ts DESC LIMIT 1").arg(kRecordColumns))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (q.next()) {
        recordJson = recordRowToJson(q);
        found = true;
    }
    return true;
}

bool DatabaseManager::queryHistory(const QString &deviceId, qint64 fromTs, qint64 toTs, int limit,
                                   QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "SELECT %1 FROM vital_record WHERE device_id = ? AND ts >= ? AND ts <= ? "
            "ORDER BY ts DESC LIMIT ?").arg(kRecordColumns))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(fromTs);
    q.addBindValue(toTs);
    q.addBindValue(limit);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    // 先按时间倒序取最近 limit 条，再翻成时间升序返回，方便画曲线
    QVector<QJsonObject> desc;
    while (q.next())
        desc.append(recordRowToJson(q));
    for (qsizetype i = desc.size() - 1; i >= 0; --i)
        rows.append(desc.at(i));
    return true;
}

bool DatabaseManager::queryStats(const QString &deviceId, qint64 fromTs, QJsonObject &stats,
                                 QString *error)
{
    stats = QJsonObject();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "SELECT COUNT(*) AS n, "
            "AVG(hr) AS hr_avg, MIN(hr) AS hr_min, MAX(hr) AS hr_max, "
            "AVG(spo2) AS spo2_avg, MIN(spo2) AS spo2_min, MAX(spo2) AS spo2_max, "
            "AVG(resp) AS resp_avg, MIN(resp) AS resp_min, MAX(resp) AS resp_max, "
            "AVG(temp) AS temp_avg, MIN(temp) AS temp_min, MAX(temp) AS temp_max "
            "FROM vital_record WHERE device_id = ? AND ts >= ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(fromTs);

    if (!q.exec() || !q.next()) {
        processError(q.lastError(), error);
        return false;
    }

    stats.insert(QStringLiteral("count"), q.value(QStringLiteral("n")).toLongLong());

    auto metric = [&q](const QString &prefix) {
        QJsonObject m;
        auto num = [](const QVariant &v) -> QJsonValue {
            if (v.isNull())
                return QJsonValue(QJsonValue::Null);
            return QJsonValue(qRound(v.toDouble() * 10.0) / 10.0);
        };
        m.insert(QStringLiteral("avg"), num(q.value(prefix + QStringLiteral("_avg"))));
        m.insert(QStringLiteral("min"), num(q.value(prefix + QStringLiteral("_min"))));
        m.insert(QStringLiteral("max"), num(q.value(prefix + QStringLiteral("_max"))));
        return m;
    };
    stats.insert(QStringLiteral("hr"), metric(QStringLiteral("hr")));
    stats.insert(QStringLiteral("spo2"), metric(QStringLiteral("spo2")));
    stats.insert(QStringLiteral("resp"), metric(QStringLiteral("resp")));
    stats.insert(QStringLiteral("temp"), metric(QStringLiteral("temp")));
    return true;
}

// =====================================================================
// 个体化基线（定时分析）
// =====================================================================

bool DatabaseManager::queryDeviceIds(QStringList &ids, QString *error)
{
    ids.clear();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT device_id FROM device ORDER BY device_id"))) {
        processError(q.lastError(), error);
        return false;
    }
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    while (q.next())
        ids << q.value(0).toString();
    return true;
}

bool DatabaseManager::queryMetricSamples(const QString &deviceId, const QString &metric, qint64 fromTs,
                                         int maxSamples, QVector<double> &values, qint64 &minTs,
                                         qint64 &maxTs, QString *error)
{
    values.clear();
    minTs = 0;
    maxTs = 0;

    // metric 要拼进 SQL 列名，只允许白名单里的四个，避免注入
    static const QStringList allowed = {
        QStringLiteral("hr"), QStringLiteral("spo2"), QStringLiteral("resp"), QStringLiteral("temp"),
    };
    if (!allowed.contains(metric)) {
        if (error)
            *error = QStringLiteral("未知指标：%1").arg(metric);
        return false;
    }

    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT ts, %1 FROM vital_record "
                                  "WHERE device_id = ? AND ts >= ? AND %1 IS NOT NULL "
                                  "ORDER BY ts DESC LIMIT ?").arg(metric))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(fromTs);
    q.addBindValue(maxSamples);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    // 查询取的是“最新 maxSamples 条”（时间倒序），这里翻回时间正序
    QVector<qint64> stamps;
    QVector<double> valueDesc;
    while (q.next()) {
        stamps.append(q.value(0).toLongLong());
        valueDesc.append(q.value(1).toDouble());
    }
    values.reserve(valueDesc.size());
    for (qsizetype i = valueDesc.size() - 1; i >= 0; --i)
        values.append(valueDesc.at(i));
    if (!stamps.isEmpty()) {
        minTs = stamps.last();    // 倒序列表的最后一个是最早的
        maxTs = stamps.first();
    }
    return true;
}

bool DatabaseManager::queryMetricSamplesWithTs(const QString &deviceId, const QString &metric, qint64 fromTs,
                                               qint64 toTs, int maxSamples, bool restOnly,
                                               QVector<qint64> &stamps, QVector<double> &values, QString *error)
{
    stamps.clear();
    values.clear();

    static const QStringList allowed = {
        QStringLiteral("hr"), QStringLiteral("spo2"), QStringLiteral("resp"), QStringLiteral("temp"),
    };
    if (!allowed.contains(metric)) {
        if (error)
            *error = QStringLiteral("未知指标：%1").arg(metric);
        return false;
    }

    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QString sql = QStringLiteral("SELECT ts, %1 FROM vital_record "
                                 "WHERE device_id = ? AND ts >= ? AND ts < ? AND %1 IS NOT NULL").arg(metric);
    if (restOnly) {
        sql += QStringLiteral(" AND (activity IS NULL OR LOWER(TRIM(activity)) NOT IN "
                              "('walk','walking','run','running','move','moving','active','exercise'))");
    }
    sql += QStringLiteral(" ORDER BY ts DESC LIMIT ?");

    QSqlQuery q(m_db);
    if (!q.prepare(sql)) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(fromTs);
    q.addBindValue(toTs);
    q.addBindValue(maxSamples);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    QVector<qint64> tsDesc;
    QVector<double> valDesc;
    while (q.next()) {
        tsDesc.append(q.value(0).toLongLong());
        valDesc.append(q.value(1).toDouble());
    }
    stamps.reserve(tsDesc.size());
    values.reserve(valDesc.size());
    for (qsizetype i = tsDesc.size() - 1; i >= 0; --i) {   // 倒序 → 时间正序
        stamps.append(tsDesc.at(i));
        values.append(valDesc.at(i));
    }
    return true;
}

bool DatabaseManager::upsertBaseline(const Baseline &baseline, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    const QVariant center = baseline.sampleCount > 0 ? QVariant(baseline.center) : QVariant();
    const QVariant spread = baseline.sampleCount > 0 ? QVariant(baseline.spread) : QVariant();
    const QVariant windowStart = baseline.windowStartTs > 0 ? QVariant(baseline.windowStartTs) : QVariant();
    const QVariant windowEnd = baseline.windowEndTs > 0 ? QVariant(baseline.windowEndTs) : QVariant();
    const int personalized = baseline.personalized ? 1 : 0;

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO device_baseline "
            "(device_id, metric, sample_count, center, spread, low_limit, high_limit, personalized, "
            " window_start_ts, window_end_ts, vol_short, vol_long, vol_ratio, updated_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, NOW(3)) "
            "ON DUPLICATE KEY UPDATE "
            "sample_count = ?, center = ?, spread = ?, low_limit = ?, high_limit = ?, "
            "personalized = ?, window_start_ts = ?, window_end_ts = ?, "
            "vol_short = ?, vol_long = ?, vol_ratio = ?, updated_at = NOW(3)"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(baseline.deviceId);
    q.addBindValue(baseline.metric);
    q.addBindValue(baseline.sampleCount);
    q.addBindValue(center);
    q.addBindValue(spread);
    q.addBindValue(baseline.lowLimit);
    q.addBindValue(baseline.highLimit);
    q.addBindValue(personalized);
    q.addBindValue(windowStart);
    q.addBindValue(windowEnd);
    q.addBindValue(baseline.volShort);
    q.addBindValue(baseline.volLong);
    q.addBindValue(baseline.volRatio);
    // ON DUPLICATE KEY UPDATE 部分
    q.addBindValue(baseline.sampleCount);
    q.addBindValue(center);
    q.addBindValue(spread);
    q.addBindValue(baseline.lowLimit);
    q.addBindValue(baseline.highLimit);
    q.addBindValue(personalized);
    q.addBindValue(windowStart);
    q.addBindValue(windowEnd);
    q.addBindValue(baseline.volShort);
    q.addBindValue(baseline.volLong);
    q.addBindValue(baseline.volRatio);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::queryBaselines(const QString &deviceId, QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    const QString selectSql = QStringLiteral(
        "SELECT device_id, metric, sample_count, center, spread, low_limit, high_limit, personalized, "
        "window_start_ts, window_end_ts, vol_short, vol_long, vol_ratio, "
        "CAST(UNIX_TIMESTAMP(updated_at) AS SIGNED) AS updated_at "
        "FROM device_baseline ");

    QSqlQuery q(m_db);
    const bool prepared = deviceId.isEmpty()
        ? q.prepare(selectSql + QStringLiteral("ORDER BY device_id, metric"))
        : q.prepare(selectSql + QStringLiteral("WHERE device_id = ? ORDER BY device_id, metric"));
    if (!prepared) {
        processError(q.lastError(), error);
        return false;
    }
    if (!deviceId.isEmpty())
        q.addBindValue(deviceId);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    auto doubleJson = [](const QVariant &v) -> QJsonValue {
        if (v.isNull())
            return QJsonValue(QJsonValue::Null);
        return QJsonValue(qRound(v.toDouble() * 100.0) / 100.0);
    };

    while (q.next()) {
        QJsonObject o;
        o.insert(QStringLiteral("deviceId"), q.value(QStringLiteral("device_id")).toString());
        o.insert(QStringLiteral("metric"), q.value(QStringLiteral("metric")).toString());
        o.insert(QStringLiteral("sampleCount"), q.value(QStringLiteral("sample_count")).toInt());
        o.insert(QStringLiteral("center"), doubleJson(q.value(QStringLiteral("center"))));
        o.insert(QStringLiteral("spread"), doubleJson(q.value(QStringLiteral("spread"))));
        o.insert(QStringLiteral("lowLimit"), doubleJson(q.value(QStringLiteral("low_limit"))));
        o.insert(QStringLiteral("highLimit"), doubleJson(q.value(QStringLiteral("high_limit"))));
        o.insert(QStringLiteral("personalized"), q.value(QStringLiteral("personalized")).toInt() == 1);
        o.insert(QStringLiteral("windowStartTs"), nullableLongLong(q.value(QStringLiteral("window_start_ts"))));
        o.insert(QStringLiteral("windowEndTs"), nullableLongLong(q.value(QStringLiteral("window_end_ts"))));
        o.insert(QStringLiteral("volShort"), doubleJson(q.value(QStringLiteral("vol_short"))));
        o.insert(QStringLiteral("volLong"), doubleJson(q.value(QStringLiteral("vol_long"))));
        o.insert(QStringLiteral("volRatio"), doubleJson(q.value(QStringLiteral("vol_ratio"))));
        o.insert(QStringLiteral("updatedAt"), q.value(QStringLiteral("updated_at")).toLongLong());
        rows.append(o);
    }
    return true;
}

// =====================================================================
// 预警事件
// =====================================================================

bool DatabaseManager::insertAlert(const AlertEvent &event, qint64 *idOut, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO alert_event "
            "(device_id, ts, alert_type, metric, direction, level, value, threshold, "
            " baseline_center, baseline_spread, personalized, consecutive_count, message, "
            " trigger_rule, risk_score, z_score, vol_ratio) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
        processError(q.lastError(), error);
        return false;
    }
    const bool hasRule = !event.triggerRule.isEmpty();   // 旧版逐指标路径：新列写 NULL
    q.addBindValue(event.deviceId);
    q.addBindValue(event.ts);
    q.addBindValue(event.alertType);
    q.addBindValue(event.metric);
    q.addBindValue(event.direction);
    q.addBindValue(event.level);
    q.addBindValue(event.value);
    q.addBindValue(event.threshold);
    q.addBindValue(event.personalized ? QVariant(event.baselineCenter) : QVariant());
    q.addBindValue(event.personalized ? QVariant(event.baselineSpread) : QVariant());
    q.addBindValue(event.personalized ? 1 : 0);
    q.addBindValue(event.consecutiveCount);
    q.addBindValue(event.message.left(255));
    q.addBindValue(hasRule ? QVariant(event.triggerRule.left(24)) : QVariant());
    q.addBindValue(hasRule ? QVariant(event.riskScore) : QVariant());
    q.addBindValue(hasRule ? QVariant(event.zScore) : QVariant());
    q.addBindValue(hasRule ? QVariant(event.volRatio) : QVariant());

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (idOut)
        *idOut = q.lastInsertId().toLongLong();
    return true;
}

bool DatabaseManager::queryAlerts(const QString &deviceId, int limit, QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    const QString selectSql = QStringLiteral(
        "SELECT id, device_id, ts, alert_type, metric, direction, level, value, threshold, "
        "baseline_center, baseline_spread, personalized, consecutive_count, message, acknowledged, "
        "trigger_rule, risk_score, z_score, vol_ratio, "
        "CAST(UNIX_TIMESTAMP(acknowledged_at) AS SIGNED) AS acknowledged_at, "
        "CAST(UNIX_TIMESTAMP(created_at) AS SIGNED) AS created_at "
        "FROM alert_event ");

    QSqlQuery q(m_db);
    const bool prepared = deviceId.isEmpty()
        ? q.prepare(selectSql + QStringLiteral("ORDER BY ts DESC, id DESC LIMIT ?"))
        : q.prepare(selectSql + QStringLiteral("WHERE device_id = ? ORDER BY ts DESC, id DESC LIMIT ?"));
    if (!prepared) {
        processError(q.lastError(), error);
        return false;
    }
    if (!deviceId.isEmpty())
        q.addBindValue(deviceId);
    q.addBindValue(limit);

    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    auto doubleJson = [](const QVariant &v) -> QJsonValue {
        if (v.isNull())
            return QJsonValue(QJsonValue::Null);
        return QJsonValue(v.toDouble());
    };

    while (q.next()) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), q.value(QStringLiteral("id")).toLongLong());
        o.insert(QStringLiteral("deviceId"), q.value(QStringLiteral("device_id")).toString());
        const qint64 ts = q.value(QStringLiteral("ts")).toLongLong();
        o.insert(QStringLiteral("ts"), ts);
        o.insert(QStringLiteral("tsText"),
                 QDateTime::fromSecsSinceEpoch(ts).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        o.insert(QStringLiteral("alertType"), q.value(QStringLiteral("alert_type")).toString());
        o.insert(QStringLiteral("metric"), q.value(QStringLiteral("metric")).toString());
        o.insert(QStringLiteral("direction"), q.value(QStringLiteral("direction")).toInt());
        const int level = q.value(QStringLiteral("level")).toInt();
        o.insert(QStringLiteral("level"), level);
        o.insert(QStringLiteral("levelText"), alertLevelText(level));
        o.insert(QStringLiteral("value"), q.value(QStringLiteral("value")).toDouble());
        o.insert(QStringLiteral("threshold"), q.value(QStringLiteral("threshold")).toDouble());
        o.insert(QStringLiteral("baselineCenter"), doubleJson(q.value(QStringLiteral("baseline_center"))));
        o.insert(QStringLiteral("baselineSpread"), doubleJson(q.value(QStringLiteral("baseline_spread"))));
        o.insert(QStringLiteral("personalized"), q.value(QStringLiteral("personalized")).toInt() == 1);
        o.insert(QStringLiteral("consecutiveCount"), q.value(QStringLiteral("consecutive_count")).toInt());
        o.insert(QStringLiteral("message"), q.value(QStringLiteral("message")).toString());
        o.insert(QStringLiteral("acknowledged"), q.value(QStringLiteral("acknowledged")).toInt() == 1);
        o.insert(QStringLiteral("acknowledgedAt"), nullableLongLong(q.value(QStringLiteral("acknowledged_at"))));
        o.insert(QStringLiteral("createdAt"), q.value(QStringLiteral("created_at")).toLongLong());
        o.insert(QStringLiteral("triggerRule"), q.value(QStringLiteral("trigger_rule")).isNull()
                                                   ? QJsonValue(QJsonValue::Null)
                                                   : QJsonValue(q.value(QStringLiteral("trigger_rule")).toString()));
        o.insert(QStringLiteral("riskScore"), doubleJson(q.value(QStringLiteral("risk_score"))));
        o.insert(QStringLiteral("zScore"), doubleJson(q.value(QStringLiteral("z_score"))));
        o.insert(QStringLiteral("volRatio"), doubleJson(q.value(QStringLiteral("vol_ratio"))));
        rows.append(o);
    }
    return true;
}

bool DatabaseManager::acknowledgeAlert(qint64 id, bool &found, bool &alreadyAcknowledged, QString *error)
{
    found = false;
    alreadyAcknowledged = false;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT acknowledged FROM alert_event WHERE id = ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(id);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (!q.next())
        return true;   // 没有这条预警：found 保持 false

    found = true;
    if (q.value(0).toInt() == 1) {
        alreadyAcknowledged = true;
        return true;
    }

    QSqlQuery update(m_db);
    if (!update.prepare(QStringLiteral(
            "UPDATE alert_event SET acknowledged = 1, acknowledged_at = NOW(3) WHERE id = ?"))) {
        processError(update.lastError(), error);
        return false;
    }
    update.addBindValue(id);
    if (!update.exec()) {
        processError(update.lastError(), error);
        return false;
    }
    return true;
}

// =====================================================================
// 小时汇总（v0.3 数据量治理）
// =====================================================================

bool DatabaseManager::addHourlySamples(const VitalRecord &record, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    struct Sample { QString metric; double value; };
    QVector<Sample> samples;
    if (record.hasHr)
        samples.append({QStringLiteral("hr"), static_cast<double>(record.hr)});
    if (record.hasSpo2)
        samples.append({QStringLiteral("spo2"), static_cast<double>(record.spo2)});
    if (record.hasResp)
        samples.append({QStringLiteral("resp"), static_cast<double>(record.resp)});
    if (record.hasTemp)
        samples.append({QStringLiteral("temp"), record.temp});
    if (samples.isEmpty())
        return true;

    // ts 是 Unix 秒，向下取整到整点作为“小时桶”的编号
    const qint64 bucketTs = (record.ts / 3600) * 3600;

    // 增量维护：同桶再来一条就滚动更新 avg / min / max / count。
    // 注意 MySQL 的 ON DUPLICATE KEY UPDATE 从左到右求值：avg 用的是“旧的 sample_count”，
    // 所以 sample_count 的自增必须写在最后一行。
    const QString sql = QStringLiteral(
        "INSERT INTO vital_hourly "
        "(device_id, bucket_ts, metric, sample_count, avg_value, min_value, max_value) "
        "VALUES (?, ?, ?, 1, ?, ?, ?) "
        "ON DUPLICATE KEY UPDATE "
        "avg_value = (avg_value * sample_count + VALUES(avg_value)) / (sample_count + 1), "
        "min_value = LEAST(min_value, VALUES(min_value)), "
        "max_value = GREATEST(max_value, VALUES(max_value)), "
        "sample_count = sample_count + 1");

    for (const Sample &sample : samples) {
        QSqlQuery q(m_db);
        if (!q.prepare(sql)) {
            processError(q.lastError(), error);
            return false;
        }
        q.addBindValue(record.deviceId);
        q.addBindValue(bucketTs);
        q.addBindValue(sample.metric);
        q.addBindValue(sample.value);
        q.addBindValue(sample.value);
        q.addBindValue(sample.value);
        if (!q.exec()) {
            processError(q.lastError(), error);
            return false;
        }
    }
    return true;
}

bool DatabaseManager::queryHourlySamples(const QString &deviceId, const QString &metric, qint64 fromTs,
                                         QVector<double> &values, qint64 &minTs, qint64 &maxTs,
                                         QString *error)
{
    values.clear();
    minTs = 0;
    maxTs = 0;

    static const QStringList allowed = {
        QStringLiteral("hr"), QStringLiteral("spo2"), QStringLiteral("resp"), QStringLiteral("temp"),
    };
    if (!allowed.contains(metric)) {
        if (error)
            *error = QStringLiteral("未知指标：%1").arg(metric);
        return false;
    }

    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "SELECT bucket_ts, avg_value FROM vital_hourly "
            "WHERE device_id = ? AND metric = ? AND bucket_ts >= ? AND avg_value IS NOT NULL "
            "ORDER BY bucket_ts ASC"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(metric);
    q.addBindValue(fromTs);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    while (q.next()) {
        const qint64 bucketTs = q.value(0).toLongLong();
        if (minTs == 0)
            minTs = bucketTs;
        maxTs = bucketTs;
        values.append(q.value(1).toDouble());
    }
    return true;
}

bool DatabaseManager::queryHourlyRange(const QString &deviceId, qint64 fromTs, qint64 toTs,
                                       QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "SELECT bucket_ts, metric, sample_count, avg_value, min_value, max_value "
            "FROM vital_hourly "
            "WHERE device_id = ? AND bucket_ts >= ? AND bucket_ts <= ? "
            "ORDER BY bucket_ts ASC, metric ASC"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(fromTs);
    q.addBindValue(toTs);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    auto doubleJson = [](const QVariant &v) -> QJsonValue {
        if (v.isNull())
            return QJsonValue(QJsonValue::Null);
        return QJsonValue(qRound(v.toDouble() * 100.0) / 100.0);
    };

    while (q.next()) {
        QJsonObject o;
        const qint64 bucketTs = q.value(QStringLiteral("bucket_ts")).toLongLong();
        o.insert(QStringLiteral("bucketTs"), bucketTs);
        o.insert(QStringLiteral("bucketText"),
                 QDateTime::fromSecsSinceEpoch(bucketTs).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        o.insert(QStringLiteral("metric"), q.value(QStringLiteral("metric")).toString());
        o.insert(QStringLiteral("sampleCount"), q.value(QStringLiteral("sample_count")).toInt());
        o.insert(QStringLiteral("avg"), doubleJson(q.value(QStringLiteral("avg_value"))));
        o.insert(QStringLiteral("min"), doubleJson(q.value(QStringLiteral("min_value"))));
        o.insert(QStringLiteral("max"), doubleJson(q.value(QStringLiteral("max_value"))));
        rows.append(o);
    }
    return true;
}

// =====================================================================
// 数据清理（定期删除过期数据）
// =====================================================================

bool DatabaseManager::deleteOldRecords(qint64 cutoffTs, int batchLimit, int *deleted, QString *error)
{
    if (deleted)
        *deleted = 0;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("DELETE FROM vital_record WHERE ts < ? ORDER BY ts LIMIT ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(cutoffTs);
    q.addBindValue(batchLimit);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (deleted)
        *deleted = static_cast<int>(q.numRowsAffected());
    return true;
}

bool DatabaseManager::deleteOldRejects(int days, int batchLimit, int *deleted, QString *error)
{
    if (deleted)
        *deleted = 0;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    // 用服务端本地时间算截止时刻（received_at 是 DATETIME，没有时区）
    const QString cutoff = QDateTime::currentDateTime()
                               .addDays(-days)
                               .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "DELETE FROM vital_reject WHERE received_at < ? ORDER BY id LIMIT ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(cutoff);
    q.addBindValue(batchLimit);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (deleted)
        *deleted = static_cast<int>(q.numRowsAffected());
    return true;
}

// =====================================================================
// 日级汇总（v0.4）
// =====================================================================

bool DatabaseManager::addDailySamples(const VitalRecord &record, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    struct Sample { QString metric; double value; };
    QVector<Sample> samples;
    if (record.hasHr)
        samples.append({QStringLiteral("hr"), static_cast<double>(record.hr)});
    if (record.hasSpo2)
        samples.append({QStringLiteral("spo2"), static_cast<double>(record.spo2)});
    if (record.hasResp)
        samples.append({QStringLiteral("resp"), static_cast<double>(record.resp)});
    if (record.hasTemp)
        samples.append({QStringLiteral("temp"), record.temp});
    if (samples.isEmpty())
        return true;

    // 日桶按“本地日历日”取当天 0 点（和小时桶的 UTC 整点不同，日界对用户更直觉）
    const QDate day = QDateTime::fromSecsSinceEpoch(record.ts).date();
    const qint64 dayTs = day.startOfDay().toSecsSinceEpoch();

    const QString sql = QStringLiteral(
        "INSERT INTO vital_daily "
        "(device_id, day_ts, metric, sample_count, avg_value, min_value, max_value) "
        "VALUES (?, ?, ?, 1, ?, ?, ?) "
        "ON DUPLICATE KEY UPDATE "
        "avg_value = (avg_value * sample_count + VALUES(avg_value)) / (sample_count + 1), "
        "min_value = LEAST(min_value, VALUES(min_value)), "
        "max_value = GREATEST(max_value, VALUES(max_value)), "
        "sample_count = sample_count + 1");

    for (const Sample &sample : samples) {
        QSqlQuery q(m_db);
        if (!q.prepare(sql)) {
            processError(q.lastError(), error);
            return false;
        }
        q.addBindValue(record.deviceId);
        q.addBindValue(dayTs);
        q.addBindValue(sample.metric);
        q.addBindValue(sample.value);
        q.addBindValue(sample.value);
        q.addBindValue(sample.value);
        if (!q.exec()) {
            processError(q.lastError(), error);
            return false;
        }
    }
    return true;
}

bool DatabaseManager::queryDailyRange(const QString &deviceId, qint64 fromTs, qint64 toTs,
                                      QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "SELECT day_ts, metric, sample_count, avg_value, min_value, max_value "
            "FROM vital_daily "
            "WHERE device_id = ? AND day_ts >= ? AND day_ts <= ? "
            "ORDER BY day_ts ASC, metric ASC"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(fromTs);
    q.addBindValue(toTs);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    auto doubleJson = [](const QVariant &v) -> QJsonValue {
        if (v.isNull())
            return QJsonValue(QJsonValue::Null);
        return QJsonValue(qRound(v.toDouble() * 100.0) / 100.0);
    };

    while (q.next()) {
        QJsonObject o;
        const qint64 dayTs = q.value(QStringLiteral("day_ts")).toLongLong();
        o.insert(QStringLiteral("dayTs"), dayTs);
        o.insert(QStringLiteral("dayText"),
                 QDateTime::fromSecsSinceEpoch(dayTs).toString(QStringLiteral("yyyy-MM-dd")));
        o.insert(QStringLiteral("metric"), q.value(QStringLiteral("metric")).toString());
        o.insert(QStringLiteral("sampleCount"), q.value(QStringLiteral("sample_count")).toInt());
        o.insert(QStringLiteral("avg"), doubleJson(q.value(QStringLiteral("avg_value"))));
        o.insert(QStringLiteral("min"), doubleJson(q.value(QStringLiteral("min_value"))));
        o.insert(QStringLiteral("max"), doubleJson(q.value(QStringLiteral("max_value"))));
        rows.append(o);
    }
    return true;
}

// =====================================================================
// 设备在线状态 / 设备管理 / 数据质量（v0.5）
// =====================================================================

bool DatabaseManager::setDeviceOnline(const QString &deviceId, bool online, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO device (device_id, online, status_updated_at) VALUES (?, ?, NOW()) "
            "ON DUPLICATE KEY UPDATE online = ?, status_updated_at = NOW()"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(online ? 1 : 0);
    q.addBindValue(online ? 1 : 0);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::renameDevice(const QString &deviceId, const QString &displayName, bool &found,
                                   QString *error)
{
    found = false;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery update(m_db);
    if (!update.prepare(QStringLiteral("UPDATE device SET display_name = ? WHERE device_id = ?"))) {
        processError(update.lastError(), error);
        return false;
    }
    update.addBindValue(displayName);
    update.addBindValue(deviceId);
    if (!update.exec()) {
        processError(update.lastError(), error);
        return false;
    }
    if (update.numRowsAffected() > 0) {
        found = true;
        return true;
    }

    // 影响 0 行：可能是名字没变，也可能设备不存在——再查一下
    QSqlQuery check(m_db);
    if (!check.prepare(QStringLiteral("SELECT COUNT(*) FROM device WHERE device_id = ?"))) {
        processError(check.lastError(), error);
        return false;
    }
    check.addBindValue(deviceId);
    if (!check.exec() || !check.next()) {
        processError(check.lastError(), error);
        return false;
    }
    found = check.value(0).toInt() > 0;
    return true;
}

bool DatabaseManager::queryRejects(const QString &deviceId, int limit, QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    const QString selectSql = QStringLiteral(
        "SELECT id, device_id, topic, payload, reason, "
        "CAST(UNIX_TIMESTAMP(received_at) AS SIGNED) AS received_at "
        "FROM vital_reject ");
    QSqlQuery q(m_db);
    const bool prepared = deviceId.isEmpty()
        ? q.prepare(selectSql + QStringLiteral("ORDER BY id DESC LIMIT ?"))
        : q.prepare(selectSql + QStringLiteral("WHERE device_id = ? ORDER BY id DESC LIMIT ?"));
    if (!prepared) {
        processError(q.lastError(), error);
        return false;
    }
    if (!deviceId.isEmpty())
        q.addBindValue(deviceId);
    q.addBindValue(limit);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }

    while (q.next()) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), q.value(QStringLiteral("id")).toLongLong());
        o.insert(QStringLiteral("deviceId"), nullableString(q.value(QStringLiteral("device_id"))));
        o.insert(QStringLiteral("topic"), nullableString(q.value(QStringLiteral("topic"))));
        o.insert(QStringLiteral("reason"), q.value(QStringLiteral("reason")).toString());
        const QString payload = q.value(QStringLiteral("payload")).toString();
        o.insert(QStringLiteral("payload"), payload.left(300));
        const qint64 receivedAt = q.value(QStringLiteral("received_at")).toLongLong();
        o.insert(QStringLiteral("receivedAt"), receivedAt);
        o.insert(QStringLiteral("receivedAtText"),
                 QDateTime::fromSecsSinceEpoch(receivedAt).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        rows.append(o);
    }
    return true;
}

bool DatabaseManager::queryRejectStats(int hours, QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    const QString cutoff = QDateTime::currentDateTime()
                               .addSecs(-static_cast<qint64>(hours) * 3600)
                               .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "SELECT reason, COUNT(*) AS n FROM vital_reject "
            "WHERE received_at >= ? GROUP BY reason ORDER BY n DESC"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(cutoff);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    while (q.next()) {
        QJsonObject o;
        o.insert(QStringLiteral("reason"), q.value(QStringLiteral("reason")).toString());
        o.insert(QStringLiteral("count"), q.value(QStringLiteral("n")).toLongLong());
        rows.append(o);
    }
    return true;
}

// =====================================================================
// 云端指令（v0.9）：device_command 表
// =====================================================================

namespace {

QString commandStatusText(const QString &status)
{
    if (status == QLatin1String("sent"))
        return QStringLiteral("已下发，等待设备回执");
    if (status == QLatin1String("acked"))
        return QStringLiteral("设备已确认");
    if (status == QLatin1String("failed"))
        return QStringLiteral("设备执行失败");
    if (status == QLatin1String("timeout"))
        return QStringLiteral("超时未确认");
    return status;
}

// 一行 device_command → 接口里的指令 JSON
QJsonObject commandRowToJson(const QSqlQuery &q)
{
    QJsonObject o;
    o.insert(QStringLiteral("cmdId"), q.value(QStringLiteral("cmd_id")).toString());
    o.insert(QStringLiteral("deviceId"), q.value(QStringLiteral("device_id")).toString());
    o.insert(QStringLiteral("type"), q.value(QStringLiteral("type")).toString());

    // params 在库里存的是 JSON 文本（如 {"interval":30}）：能解析就返回对象，不能就原样返回字符串
    const QVariant paramsValue = q.value(QStringLiteral("params"));
    if (paramsValue.isNull() || paramsValue.toString().trimmed().isEmpty()) {
        o.insert(QStringLiteral("params"), QJsonObject());
    } else {
        const QJsonDocument doc = QJsonDocument::fromJson(paramsValue.toString().toUtf8());
        if (doc.isObject())
            o.insert(QStringLiteral("params"), doc.object());
        else
            o.insert(QStringLiteral("params"), paramsValue.toString());
    }

    const QString status = q.value(QStringLiteral("status")).toString();
    o.insert(QStringLiteral("status"), status);
    o.insert(QStringLiteral("statusText"), commandStatusText(status));
    o.insert(QStringLiteral("issuedAt"), nullableLongLong(q.value(QStringLiteral("issued_at"))));
    o.insert(QStringLiteral("sentAt"), nullableLongLong(q.value(QStringLiteral("sent_at"))));
    o.insert(QStringLiteral("ackedAt"), nullableLongLong(q.value(QStringLiteral("acked_at"))));
    o.insert(QStringLiteral("result"), nullableString(q.value(QStringLiteral("result"))));
    return o;
}

const QString kCommandColumns = QStringLiteral(
    "cmd_id, device_id, type, params, status, "
    "CAST(UNIX_TIMESTAMP(issued_at) AS SIGNED) AS issued_at, "
    "CAST(UNIX_TIMESTAMP(sent_at) AS SIGNED) AS sent_at, "
    "CAST(UNIX_TIMESTAMP(acked_at) AS SIGNED) AS acked_at, result");

} // namespace

bool DatabaseManager::deviceExists(const QString &deviceId, bool &exists, QString *error)
{
    exists = false;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT COUNT(*) FROM device WHERE device_id = ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    if (!q.exec() || !q.next()) {
        processError(q.lastError(), error);
        return false;
    }
    exists = q.value(0).toInt() > 0;
    return true;
}

bool DatabaseManager::setDeviceHwState(const QString &deviceId, const QString &state, qint64 ts,
                                       QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    // 设备不存在时顺手登记一行（和 setDeviceOnline 一个套路）
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO device (device_id, hw_state, hw_state_ts, hw_state_at) VALUES (?, ?, ?, NOW(3)) "
            "ON DUPLICATE KEY UPDATE hw_state = ?, hw_state_ts = ?, hw_state_at = NOW(3)"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    q.addBindValue(state);
    q.addBindValue(ts);
    q.addBindValue(state);
    q.addBindValue(ts);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::queryDeviceHwState(const QString &deviceId, QString &state, QString *error)
{
    state.clear();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT hw_state FROM device WHERE device_id = ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(deviceId);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (q.next() && !q.value(0).isNull())
        state = q.value(0).toString();
    return true;
}

bool DatabaseManager::insertCommand(const QString &cmdId, const QString &deviceId, const QString &type,
                                    const QString &paramsJson, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO device_command (cmd_id, device_id, type, params, status, issued_at, sent_at) "
            "VALUES (?, ?, ?, ?, 'sent', NOW(3), NOW(3))"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(cmdId);
    q.addBindValue(deviceId);
    q.addBindValue(type);
    q.addBindValue(paramsJson.isEmpty() ? QVariant() : QVariant(paramsJson));
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::applyCommandAck(const QString &cmdId, bool ok, const QString &result, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    // 不管当前是 sent 还是已经 timeout，只要回执到了就按回执更正（迟到的回执也算数）
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "UPDATE device_command SET status = ?, acked_at = NOW(3), result = ? WHERE cmd_id = ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(ok ? QStringLiteral("acked") : QStringLiteral("failed"));
    q.addBindValue(result.isEmpty() ? QVariant() : QVariant(result));
    q.addBindValue(cmdId);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::applyCommandTimeout(const QString &cmdId, const QString &result, QString *error)
{
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    // 只把仍是 sent 的标成 timeout：已 acked / failed 的不能被覆盖
    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral(
            "UPDATE device_command SET status = 'timeout', result = ? WHERE cmd_id = ? AND status = 'sent'"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(result.isEmpty() ? QVariant() : QVariant(result));
    q.addBindValue(cmdId);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    return true;
}

bool DatabaseManager::queryCommandStatus(const QString &cmdId, QString &status, bool &found, QString *error)
{
    status.clear();
    found = false;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT status FROM device_command WHERE cmd_id = ?"))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(cmdId);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (q.next()) {
        found = true;
        status = q.value(0).toString();
    }
    return true;
}

bool DatabaseManager::queryCommand(const QString &cmdId, QJsonObject &row, bool &found, QString *error)
{
    row = QJsonObject();
    found = false;
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    if (!q.prepare(QStringLiteral("SELECT %1 FROM device_command WHERE cmd_id = ?").arg(kCommandColumns))) {
        processError(q.lastError(), error);
        return false;
    }
    q.addBindValue(cmdId);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    if (q.next()) {
        found = true;
        row = commandRowToJson(q);
    }
    return true;
}

bool DatabaseManager::queryCommands(const QString &deviceId, int limit, QJsonArray &rows, QString *error)
{
    rows = QJsonArray();
    QString openError;
    if (!ensureOpen(&openError)) {
        if (error)
            *error = openError;
        return false;
    }

    QSqlQuery q(m_db);
    const bool prepared = deviceId.isEmpty()
        ? q.prepare(QStringLiteral("SELECT %1 FROM device_command "
                                   "ORDER BY issued_at DESC, cmd_id DESC LIMIT ?").arg(kCommandColumns))
        : q.prepare(QStringLiteral("SELECT %1 FROM device_command WHERE device_id = ? "
                                   "ORDER BY issued_at DESC, cmd_id DESC LIMIT ?").arg(kCommandColumns));
    if (!prepared) {
        processError(q.lastError(), error);
        return false;
    }
    if (!deviceId.isEmpty())
        q.addBindValue(deviceId);
    q.addBindValue(limit);
    if (!q.exec()) {
        processError(q.lastError(), error);
        return false;
    }
    while (q.next())
        rows.append(commandRowToJson(q));
    return true;
}
