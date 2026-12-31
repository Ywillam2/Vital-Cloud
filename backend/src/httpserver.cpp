#include "httpserver.h"

#include <QDateTime>
#include <QDebug>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

#include "databasemanager.h"
#include "commandservice.h"

namespace {

constexpr int kMaxHeaderBytes = 16 * 1024;
constexpr int kDefaultHistoryLimit = 200;
constexpr int kMaxHistoryLimit = 2000;
constexpr int kMaxStatsHours = 24 * 90;
constexpr int kDefaultAlertLimit = 50;
constexpr int kMaxAlertLimit = 500;
constexpr int kDefaultDailyDays = 30;
constexpr int kMaxDailyDays = 3650;
constexpr int kDefaultRejectLimit = 50;
constexpr int kMaxRejectLimit = 500;
constexpr int kDefaultExportLimit = 50000;
constexpr int kMaxExportLimit = 200000;
constexpr int kDefaultCmdLimit = 20;
constexpr int kMaxCmdLimit = 200;

const char *statusText(int status)
{
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    default:  return "Internal Server Error";
    }
}

QJsonObject errorBody(const QString &message)
{
    QJsonObject o;
    o.insert(QStringLiteral("error"), message);
    return o;
}

} // namespace

HttpApiServer::HttpApiServer(DatabaseManager *db, CommandService *commands, int onlineWindowSec,
                             int watchdogTimeoutSec, QObject *parent)
    : QObject(parent)
    , m_db(db)
    , m_commands(commands)
    , m_onlineWindowSec(onlineWindowSec)
    , m_watchdogTimeoutSec(watchdogTimeoutSec)
    , m_startedAtMs(QDateTime::currentMSecsSinceEpoch())
{
    connect(&m_server, &QTcpServer::newConnection, this, &HttpApiServer::onNewConnection);
}

HttpApiServer::~HttpApiServer()
{
    // 析构顺序：m_server 比 m_buffers 晚析构，它删子对象 QTcpSocket 时会同步发出 disconnected()，
    // 此时 m_buffers 已被销毁，所以先把 socket 到本对象的信号全部断开，避免访问已释放的 QHash
    m_server.close();
    const QList<QTcpSocket *> sockets =
        m_server.findChildren<QTcpSocket *>(QString(), Qt::FindDirectChildrenOnly);
    for (QTcpSocket *socket : sockets)
        socket->disconnect(this);
}

bool HttpApiServer::listen(const QString &host, quint16 port, QString *error)
{
    QHostAddress address;
    if (host.isEmpty() || host == QLatin1String("0.0.0.0")) {
        address = QHostAddress::AnyIPv4;
    } else if (host == QLatin1String("localhost")) {
        address = QHostAddress::LocalHost;
    } else if (!address.setAddress(host)) {
        if (error)
            *error = QStringLiteral("配置项 http.host 不是合法 IP 地址：%1（可填 0.0.0.0 或 127.0.0.1）").arg(host);
        return false;
    }

    if (!m_server.listen(address, port)) {
        if (error) {
            *error = QStringLiteral("HTTP 端口 %1 监听失败：%2（端口可能被占用，可改 config.json 里的 http.port）")
                         .arg(port).arg(m_server.errorString());
        }
        return false;
    }
    return true;
}

quint16 HttpApiServer::serverPort() const
{
    return m_server.serverPort();
}

void HttpApiServer::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        m_buffers.insert(socket, QByteArray());
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { onReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
            m_buffers.remove(socket);
            socket->deleteLater();
        });
    }
}

void HttpApiServer::onReadyRead(QTcpSocket *socket)
{
    auto it = m_buffers.find(socket);
    if (it == m_buffers.end())
        return;
    QByteArray &buffer = it.value();
    buffer.append(socket->readAll());

    const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        // 还没收完请求头：超过上限就直接拒绝，否则继续等
        if (buffer.size() > kMaxHeaderBytes) {
            sendJson(socket, 413, errorBody(QStringLiteral("请求头过大")));
            buffer.clear();
            socket->disconnectFromHost();
        }
        return;
    }
    if (headerEnd > qsizetype(kMaxHeaderBytes)) {
        sendJson(socket, 413, errorBody(QStringLiteral("请求头过大")));
        buffer.clear();
        socket->disconnectFromHost();
        return;
    }

    const QByteArray requestHead = buffer.left(headerEnd);
    buffer.clear();
    handleRequest(socket, requestHead);
    socket->disconnectFromHost();
}

void HttpApiServer::handleRequest(QTcpSocket *socket, const QByteArray &requestHead)
{
    // 请求行形如：GET /api/health?x=1 HTTP/1.1
    const QList<QByteArray> lines = requestHead.split('\n');
    const QByteArray requestLine = lines.isEmpty() ? QByteArray() : lines.first().trimmed();
    const QList<QByteArray> parts = requestLine.split(' ');
    if (parts.size() < 2) {
        sendJson(socket, 400, errorBody(QStringLiteral("请求行格式错误")));
        return;
    }
    const QByteArray method = parts.at(0);
    const QByteArray target = parts.at(1);

    const QUrl url(QString::fromUtf8(target));
    if (!url.isValid()) {
        sendJson(socket, 400, errorBody(QStringLiteral("请求地址不合法")));
        return;
    }

    const QString path = url.path();
    const QString queryText = url.query();
    qInfo().noquote() << QStringLiteral("[HTTP] %1 %2%3")
                             .arg(QString::fromLatin1(method), path,
                                  queryText.isEmpty() ? QString() : QStringLiteral("?") + queryText);

    if (method == "OPTIONS") {
        sendEmpty(socket, 204);        // 浏览器跨域预检
        return;
    }
    if (method != "GET" && method != "POST") {
        sendJson(socket, 405, errorBody(QStringLiteral("只支持 GET 请求（确认预警用 POST /api/alerts/ack）")));
        return;
    }

    // CSV 导出单独走（返回的不是 JSON）
    if (method == QByteArrayLiteral("GET") && path == QLatin1String("/api/export")) {
        handleExport(socket, QUrlQuery(url));
        return;
    }

    int status = 200;
    const QJsonObject body = route(path, QUrlQuery(url), method, status);
    sendJson(socket, status, body);
}

QJsonObject HttpApiServer::route(const QString &path, const QUrlQuery &query, const QByteArray &method,
                                 int &status)
{
    status = 200;
    auto serverError = [&status](const QString &detail) {
        status = 500;
        return errorBody(QStringLiteral("数据库查询失败：") + detail);
    };
    auto badRequest = [&status](const QString &message) {
        status = 400;
        return errorBody(message);
    };
    auto deviceParam = [&query]() {
        return query.queryItemValue(QStringLiteral("device"), QUrl::FullyDecoded).trimmed();
    };

    // ---------- 写操作（POST） ----------
    if (method == QByteArrayLiteral("POST")) {
        // v0.9 云端指令：POST /api/cmd?device=device001&type=set_interval&interval=30
        // （type 只能是 set_interval / report_now / ping，白名单和参数校验在 CommandService 里）
        if (path == QLatin1String("/api/cmd")) {
            if (m_commands == nullptr) {
                status = 500;
                return errorBody(QStringLiteral("云端指令服务未启用"));
            }
            const QString device = deviceParam();
            const QString type = query.queryItemValue(QStringLiteral("type"), QUrl::FullyDecoded).trimmed();
            QJsonObject command;
            int commandHttpStatus = 200;
            QString commandError;
            if (!m_commands->submit(device, type, query, command, commandHttpStatus, &commandError)) {
                status = commandHttpStatus;
                return errorBody(commandError);
            }
            QJsonObject o;
            o.insert(QStringLiteral("ok"), true);
            o.insert(QStringLiteral("command"), command);
            return o;
        }
        if (path == QLatin1String("/api/alerts/ack")) {
            const QString idText = query.queryItemValue(QStringLiteral("id"), QUrl::FullyDecoded).trimmed();
            bool ok = false;
            const qint64 id = idText.toLongLong(&ok);
            if (idText.isEmpty() || !ok || id <= 0)
                return badRequest(QStringLiteral("缺少或非法的 id 参数，例如 POST /api/alerts/ack?id=1"));

            bool found = false;
            bool already = false;
            QString dbError;
            if (!m_db->acknowledgeAlert(id, found, already, &dbError))
                return serverError(dbError);
            if (!found) {
                status = 404;
                return errorBody(QStringLiteral("预警 id=%1 不存在").arg(id));
            }
            QJsonObject o;
            o.insert(QStringLiteral("ok"), true);
            o.insert(QStringLiteral("id"), id);
            o.insert(QStringLiteral("alreadyAcknowledged"), already);
            return o;
        }
        if (path == QLatin1String("/api/device/rename")) {
            const QString device = deviceParam();
            const QString name = query.queryItemValue(QStringLiteral("name"), QUrl::FullyDecoded).trimmed();
            if (device.isEmpty())
                return badRequest(QStringLiteral("缺少 device 参数，例如 POST /api/device/rename?device=device001&name=我的机器"));
            if (name.isEmpty() || name.size() > 64)
                return badRequest(QStringLiteral("name 不能为空，且不超过 64 个字符"));

            bool found = false;
            QString dbError;
            if (!m_db->renameDevice(device, name, found, &dbError))
                return serverError(dbError);
            if (!found) {
                status = 404;
                return errorBody(QStringLiteral("设备 %1 不存在").arg(device));
            }
            QJsonObject o;
            o.insert(QStringLiteral("ok"), true);
            o.insert(QStringLiteral("device"), device);
            o.insert(QStringLiteral("displayName"), name);
            return o;
        }
        status = 405;
        return errorBody(QStringLiteral("该接口不支持 POST：%1").arg(path));
    }

    // ---------- 健康检查 ----------
    if (path == QLatin1String("/api/health")) {
        QJsonObject o;
        o.insert(QStringLiteral("status"), QStringLiteral("ok"));
        o.insert(QStringLiteral("service"), QStringLiteral("vital-cloud"));
        o.insert(QStringLiteral("serverTime"), QDateTime::currentSecsSinceEpoch());
        o.insert(QStringLiteral("serverTimeText"),
                 QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        o.insert(QStringLiteral("uptimeSec"), (QDateTime::currentMSecsSinceEpoch() - m_startedAtMs) / 1000);
        return o;
    }

    // ---------- 设备列表 ----------
    if (path == QLatin1String("/api/devices")) {
        QJsonArray rows;
        QString dbError;
        if (!m_db->queryDevices(m_onlineWindowSec, m_watchdogTimeoutSec, rows, &dbError))
            return serverError(dbError);
        QJsonObject o;
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("onlineWindowSec"), m_onlineWindowSec);
        o.insert(QStringLiteral("watchdogTimeoutSec"), m_watchdogTimeoutSec);
        o.insert(QStringLiteral("devices"), rows);
        return o;
    }

    // ---------- 最新一条 ----------
    if (path == QLatin1String("/api/vital/latest")) {
        const QString device = deviceParam();
        if (device.isEmpty())
            return badRequest(QStringLiteral("缺少 device 参数，例如 /api/vital/latest?device=device001"));
        QJsonObject record;
        bool found = false;
        QString dbError;
        if (!m_db->queryLatest(device, record, found, &dbError))
            return serverError(dbError);
        if (!found) {
            status = 404;
            return errorBody(QStringLiteral("未找到设备 %1 的数据").arg(device));
        }
        QJsonObject o;
        o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("record"), record);
        return o;
    }

    // ---------- 历史区间 ----------
    if (path == QLatin1String("/api/vital/history")) {
        const QString device = deviceParam();
        if (device.isEmpty())
            return badRequest(QStringLiteral("缺少 device 参数，例如 /api/vital/history?device=device001&limit=50"));

        const QString fromText = query.queryItemValue(QStringLiteral("from"), QUrl::FullyDecoded).trimmed();
        const QString toText = query.queryItemValue(QStringLiteral("to"), QUrl::FullyDecoded).trimmed();
        const QString limitText = query.queryItemValue(QStringLiteral("limit"), QUrl::FullyDecoded).trimmed();

        bool okFrom = true;
        bool okTo = true;
        bool okLimit = true;
        const qint64 fromTs = fromText.isEmpty() ? 0 : fromText.toLongLong(&okFrom);
        if (!okFrom)
            return badRequest(QStringLiteral("from 必须是 Unix 秒整数"));
        const qint64 toTs = toText.isEmpty() ? QDateTime::currentSecsSinceEpoch() : toText.toLongLong(&okTo);
        if (!okTo)
            return badRequest(QStringLiteral("to 必须是 Unix 秒整数"));
        int limit = limitText.isEmpty() ? kDefaultHistoryLimit : limitText.toInt(&okLimit);
        if (!okLimit || limit <= 0)
            return badRequest(QStringLiteral("limit 必须是正整数（最大 %1）").arg(kMaxHistoryLimit));
        if (limit > kMaxHistoryLimit)
            limit = kMaxHistoryLimit;
        if (fromTs > toTs)
            return badRequest(QStringLiteral("from 不能大于 to"));

        QJsonArray rows;
        QString dbError;
        if (!m_db->queryHistory(device, fromTs, toTs, limit, rows, &dbError))
            return serverError(dbError);

        QJsonObject o;
        o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("from"), fromTs);
        o.insert(QStringLiteral("to"), toTs);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("records"), rows);
        return o;
    }

    // ---------- 聚合统计 ----------
    if (path == QLatin1String("/api/vital/stats")) {
        const QString device = deviceParam();
        if (device.isEmpty())
            return badRequest(QStringLiteral("缺少 device 参数，例如 /api/vital/stats?device=device001&hours=24"));

        const QString hoursText = query.queryItemValue(QStringLiteral("hours"), QUrl::FullyDecoded).trimmed();
        bool okHours = true;
        const int hours = hoursText.isEmpty() ? 24 : hoursText.toInt(&okHours);
        if (!okHours || hours < 1 || hours > kMaxStatsHours)
            return badRequest(QStringLiteral("hours 必须是 1 ~ %1 之间的整数（默认 24）").arg(kMaxStatsHours));

        const qint64 fromTs = QDateTime::currentSecsSinceEpoch() - static_cast<qint64>(hours) * 3600;
        QJsonObject stats;
        QString dbError;
        if (!m_db->queryStats(device, fromTs, stats, &dbError))
            return serverError(dbError);

        QJsonObject o;
        o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("hours"), hours);
        o.insert(QStringLiteral("from"), fromTs);
        o.insert(QStringLiteral("stats"), stats);
        return o;
    }

    // ---------- 小时汇总（长区间曲线用，v0.3） ----------
    if (path == QLatin1String("/api/vital/hourly")) {
        const QString device = deviceParam();
        if (device.isEmpty())
            return badRequest(QStringLiteral("缺少 device 参数，例如 /api/vital/hourly?device=device001&hours=24"));

        const QString hoursText = query.queryItemValue(QStringLiteral("hours"), QUrl::FullyDecoded).trimmed();
        bool okHours = true;
        const int hours = hoursText.isEmpty() ? 24 : hoursText.toInt(&okHours);
        if (!okHours || hours < 1 || hours > kMaxStatsHours)
            return badRequest(QStringLiteral("hours 必须是 1 ~ %1 之间的整数（默认 24）").arg(kMaxStatsHours));

        const qint64 toTs = QDateTime::currentSecsSinceEpoch();
        const qint64 fromTs = toTs - static_cast<qint64>(hours) * 3600;
        QJsonArray rows;
        QString dbError;
        if (!m_db->queryHourlyRange(device, fromTs, toTs, rows, &dbError))
            return serverError(dbError);

        QJsonObject o;
        o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("hours"), hours);
        o.insert(QStringLiteral("from"), fromTs);
        o.insert(QStringLiteral("to"), toTs);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("records"), rows);
        return o;
    }

    // ---------- 日级汇总（长周期趋势用，v0.4） ----------
    if (path == QLatin1String("/api/vital/daily")) {
        const QString device = deviceParam();
        if (device.isEmpty())
            return badRequest(QStringLiteral("缺少 device 参数，例如 /api/vital/daily?device=device001&days=30"));

        const QString daysText = query.queryItemValue(QStringLiteral("days"), QUrl::FullyDecoded).trimmed();
        bool okDays = true;
        const int days = daysText.isEmpty() ? kDefaultDailyDays : daysText.toInt(&okDays);
        if (!okDays || days < 1 || days > kMaxDailyDays)
            return badRequest(QStringLiteral("days 必须是 1 ~ %1 之间的整数（默认 %2）")
                                  .arg(kMaxDailyDays).arg(kDefaultDailyDays));

        const qint64 toTs = QDateTime::currentSecsSinceEpoch();
        const qint64 fromTs = toTs - static_cast<qint64>(days) * 86400;
        QJsonArray rows;
        QString dbError;
        if (!m_db->queryDailyRange(device, fromTs, toTs, rows, &dbError))
            return serverError(dbError);

        QJsonObject o;
        o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("days"), days);
        o.insert(QStringLiteral("from"), fromTs);
        o.insert(QStringLiteral("to"), toTs);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("records"), rows);
        return o;
    }

    // ---------- 个体化基线 ----------
    if (path == QLatin1String("/api/baseline")) {
        const QString device = deviceParam();   // 可不传：不传则返回所有设备
        QJsonArray rows;
        QString dbError;
        if (!m_db->queryBaselines(device, rows, &dbError))
            return serverError(dbError);
        QJsonObject o;
        if (!device.isEmpty())
            o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("baselines"), rows);
        return o;
    }

    // ---------- 预警事件列表 ----------
    if (path == QLatin1String("/api/alerts")) {
        const QString device = deviceParam();   // 可不传：不传则返回所有设备
        const QString limitText = query.queryItemValue(QStringLiteral("limit"), QUrl::FullyDecoded).trimmed();
        bool okLimit = true;
        int limit = limitText.isEmpty() ? kDefaultAlertLimit : limitText.toInt(&okLimit);
        if (!okLimit || limit <= 0)
            return badRequest(QStringLiteral("limit 必须是正整数（最大 %1）").arg(kMaxAlertLimit));
        if (limit > kMaxAlertLimit)
            limit = kMaxAlertLimit;

        QJsonArray rows;
        QString dbError;
        if (!m_db->queryAlerts(device, limit, rows, &dbError))
            return serverError(dbError);

        QJsonObject o;
        if (!device.isEmpty())
            o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("alerts"), rows);
        return o;
    }

    // ---------- 数据质量：最近被拒收的报文（v0.5） ----------
    if (path == QLatin1String("/api/rejects")) {
        const QString device = deviceParam();
        const QString limitText = query.queryItemValue(QStringLiteral("limit"), QUrl::FullyDecoded).trimmed();
        bool okLimit = true;
        int limit = limitText.isEmpty() ? kDefaultRejectLimit : limitText.toInt(&okLimit);
        if (!okLimit || limit <= 0)
            return badRequest(QStringLiteral("limit 必须是正整数（最大 %1）").arg(kMaxRejectLimit));
        if (limit > kMaxRejectLimit)
            limit = kMaxRejectLimit;

        QJsonArray rows;
        QString dbError;
        if (!m_db->queryRejects(device, limit, rows, &dbError))
            return serverError(dbError);
        QJsonObject o;
        if (!device.isEmpty())
            o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("rejects"), rows);
        return o;
    }

    // ---------- 数据质量：按拒收原因汇总（v0.5） ----------
    if (path == QLatin1String("/api/rejects/stats")) {
        const QString hoursText = query.queryItemValue(QStringLiteral("hours"), QUrl::FullyDecoded).trimmed();
        bool okHours = true;
        const int hours = hoursText.isEmpty() ? 24 : hoursText.toInt(&okHours);
        if (!okHours || hours < 1 || hours > kMaxStatsHours)
            return badRequest(QStringLiteral("hours 必须是 1 ~ %1 之间的整数（默认 24）").arg(kMaxStatsHours));

        QJsonArray rows;
        QString dbError;
        if (!m_db->queryRejectStats(hours, rows, &dbError))
            return serverError(dbError);
        qint64 total = 0;
        for (const QJsonValue &value : rows)
            total += value.toObject().value(QStringLiteral("count")).toInteger();

        QJsonObject o;
        o.insert(QStringLiteral("hours"), hours);
        o.insert(QStringLiteral("total"), total);
        o.insert(QStringLiteral("reasons"), rows);
        return o;
    }

    // ---------- 云端指令（v0.9）：单条状态 ----------
    if (path == QLatin1String("/api/cmd")) {
        const QString id = query.queryItemValue(QStringLiteral("id"), QUrl::FullyDecoded).trimmed();
        if (id.isEmpty())
            return badRequest(QStringLiteral("缺少 id 参数，例如 /api/cmd?id=0f3c..."));
        QJsonObject command;
        bool found = false;
        QString dbError;
        if (!m_db->queryCommand(id, command, found, &dbError))
            return serverError(dbError);
        if (!found) {
            status = 404;
            return errorBody(QStringLiteral("指令 id=%1 不存在").arg(id));
        }
        QJsonObject o;
        o.insert(QStringLiteral("command"), command);
        return o;
    }

    // ---------- 云端指令（v0.9）：指令记录列表 ----------
    if (path == QLatin1String("/api/cmds")) {
        const QString device = deviceParam();
        const QString limitText = query.queryItemValue(QStringLiteral("limit"), QUrl::FullyDecoded).trimmed();
        bool okLimit = true;
        int limit = limitText.isEmpty() ? kDefaultCmdLimit : limitText.toInt(&okLimit);
        if (!okLimit || limit <= 0)
            return badRequest(QStringLiteral("limit 必须是正整数（最大 %1）").arg(kMaxCmdLimit));
        if (limit > kMaxCmdLimit)
            limit = kMaxCmdLimit;

        QJsonArray rows;
        QString dbError;
        if (!m_db->queryCommands(device, limit, rows, &dbError))
            return serverError(dbError);
        QJsonObject o;
        if (!device.isEmpty())
            o.insert(QStringLiteral("device"), device);
        o.insert(QStringLiteral("count"), static_cast<qint64>(rows.size()));
        o.insert(QStringLiteral("commands"), rows);
        return o;
    }

    status = 404;
    return errorBody(QStringLiteral("接口不存在：%1").arg(path));
}

void HttpApiServer::sendJson(QTcpSocket *socket, int status, const QJsonObject &body)
{
    const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Indented);

    QByteArray response;
    response += "HTTP/1.1 " + QByteArray::number(status) + ' ' + statusText(status) + "\r\n";
    response += "Content-Type: application/json; charset=utf-8\r\n";
    response += "Content-Length: " + QByteArray::number(static_cast<int>(payload.size())) + "\r\n";
    response += "Access-Control-Allow-Origin: *\r\n";
    response += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    response += "Access-Control-Allow-Headers: Content-Type\r\n";
    response += "Cache-Control: no-store\r\n";
    response += "Connection: close\r\n";
    response += "\r\n";
    response += payload;

    socket->write(response);
    socket->flush();
}

void HttpApiServer::sendEmpty(QTcpSocket *socket, int status)
{
    QByteArray response;
    response += "HTTP/1.1 " + QByteArray::number(status) + ' ' + statusText(status) + "\r\n";
    response += "Access-Control-Allow-Origin: *\r\n";
    response += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    response += "Access-Control-Allow-Headers: Content-Type\r\n";
    response += "Content-Length: 0\r\n";
    response += "Connection: close\r\n";
    response += "\r\n";

    socket->write(response);
    socket->flush();
}

// ---------- CSV 导出：GET /api/export?device=..&from=..&to=..&limit=..（v0.5） ----------
void HttpApiServer::handleExport(QTcpSocket *socket, const QUrlQuery &query)
{
    const QString device = query.queryItemValue(QStringLiteral("device"), QUrl::FullyDecoded).trimmed();
    if (device.isEmpty()) {
        sendJson(socket, 400, errorBody(QStringLiteral("缺少 device 参数，例如 /api/export?device=device001&from=0&to=0")));
        return;
    }

    bool okFrom = true;
    bool okTo = true;
    bool okLimit = true;
    const QString fromText = query.queryItemValue(QStringLiteral("from"), QUrl::FullyDecoded).trimmed();
    const QString toText = query.queryItemValue(QStringLiteral("to"), QUrl::FullyDecoded).trimmed();
    const QString limitText = query.queryItemValue(QStringLiteral("limit"), QUrl::FullyDecoded).trimmed();

    const qint64 fromTs = fromText.isEmpty() ? 0 : fromText.toLongLong(&okFrom);
    if (!okFrom) {
        sendJson(socket, 400, errorBody(QStringLiteral("from 必须是 Unix 秒整数")));
        return;
    }
    const qint64 toTs = toText.isEmpty() ? QDateTime::currentSecsSinceEpoch() : toText.toLongLong(&okTo);
    if (!okTo) {
        sendJson(socket, 400, errorBody(QStringLiteral("to 必须是 Unix 秒整数")));
        return;
    }
    int limit = limitText.isEmpty() ? kDefaultExportLimit : limitText.toInt(&okLimit);
    if (!okLimit || limit <= 0) {
        sendJson(socket, 400, errorBody(QStringLiteral("limit 必须是正整数（最大 %1）").arg(kMaxExportLimit)));
        return;
    }
    if (limit > kMaxExportLimit)
        limit = kMaxExportLimit;
    if (fromTs > toTs) {
        sendJson(socket, 400, errorBody(QStringLiteral("from 不能大于 to")));
        return;
    }

    QJsonArray rows;
    QString dbError;
    if (!m_db->queryHistory(device, fromTs, toTs, limit, rows, &dbError)) {
        sendJson(socket, 500, errorBody(QStringLiteral("数据库查询失败：") + dbError));
        return;
    }

    // CSV：UTF-8 带 BOM（Excel 直接打开中文不乱码）
    QString csv;
    csv.reserve(static_cast<int>(rows.size()) * 80);
    csv += QStringLiteral("device_id,ts,hr,spo2,resp,temp,activity,battery,received_at\n");

    for (const QJsonValue &value : rows) {
        const QJsonObject record = value.toObject();
        auto cell = [&record](const QString &key) -> QString {
            const QJsonValue v = record.value(key);
            if (v.isNull() || v.isUndefined())
                return QString();
            if (v.isDouble())
                return QString::number(v.toDouble(), 'g', 15);
            return v.toString();
        };
        csv += QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8,%9\n")
                   .arg(cell(QStringLiteral("deviceId")))
                   .arg(cell(QStringLiteral("ts")))
                   .arg(cell(QStringLiteral("hr")))
                   .arg(cell(QStringLiteral("spo2")))
                   .arg(cell(QStringLiteral("resp")))
                   .arg(cell(QStringLiteral("temp")))
                   .arg(cell(QStringLiteral("activity")))
                   .arg(cell(QStringLiteral("battery")))
                   .arg(cell(QStringLiteral("receivedAt")));
    }

    const QByteArray payload = QByteArray("\xEF\xBB\xBF") + csv.toUtf8();
    const QString filename =
        QStringLiteral("vital_%1_%2.csv").arg(device).arg(QDateTime::currentSecsSinceEpoch());

    QByteArray response;
    response += "HTTP/1.1 200 OK\r\n";
    response += "Content-Type: text/csv; charset=utf-8\r\n";
    response += "Content-Disposition: attachment; filename=\"" + filename.toLatin1() + "\"\r\n";
    response += "Content-Length: " + QByteArray::number(static_cast<int>(payload.size())) + "\r\n";
    response += "Access-Control-Allow-Origin: *\r\n";
    response += "Cache-Control: no-store\r\n";
    response += "Connection: close\r\n";
    response += "\r\n";
    response += payload;

    socket->write(response);
    socket->flush();
}
