#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTcpServer>

class DatabaseManager;
class QTcpSocket;
class QUrlQuery;

// 轻量 HTTP 接口：直接建在 QTcpServer 上，不依赖 Qt HTTP Server 附加模块。
// 查询类都是只读 GET，返回 JSON，并带 CORS 头（方便以后网页看板直接跨域调用）；确认预警用 POST。
//   GET  /api/health
//   GET  /api/devices
//   GET  /api/vital/latest?device=device001
//   GET  /api/vital/history?device=device001&from=&to=&limit=
//   GET  /api/vital/stats?device=device001&hours=24
//   GET  /api/vital/hourly?device=device001&hours=24   （小时汇总，v0.3）
//   GET  /api/vital/daily?device=device001&days=30     （日级汇总，v0.4）
//   GET  /api/baseline?device=device001            （个体化基线）
//   GET  /api/alerts?device=device001&limit=50     （预警事件列表）
//   POST /api/alerts/ack?id=1                      （确认预警）
//   GET  /api/rejects?device=&limit=50             （最近被拒收的报文，v0.5）
//   GET  /api/rejects/stats?hours=24               （按原因汇总的拒收统计，v0.5）
//   POST /api/device/rename?device=..&name=..      （改设备备注名，v0.5）
//   GET  /api/export?device=..&from=&to=&limit=    （导出原始记录 CSV，v0.5）
class HttpApiServer : public QObject
{
    Q_OBJECT
public:
    HttpApiServer(DatabaseManager *db, int onlineWindowSec, QObject *parent = nullptr);
    ~HttpApiServer() override;

    bool listen(const QString &host, quint16 port, QString *error);
    quint16 serverPort() const;

private slots:
    void onNewConnection();

private:
    void onReadyRead(QTcpSocket *socket);
    void handleRequest(QTcpSocket *socket, const QByteArray &requestHead);
    QJsonObject route(const QString &path, const QUrlQuery &query, const QByteArray &method, int &status);
    void handleExport(QTcpSocket *socket, const QUrlQuery &query);   // CSV 导出
    void sendJson(QTcpSocket *socket, int status, const QJsonObject &body);
    void sendEmpty(QTcpSocket *socket, int status);

    DatabaseManager *m_db = nullptr;
    int m_onlineWindowSec = 120;
    qint64 m_startedAtMs = 0;
    QTcpServer m_server;
    QHash<QTcpSocket *, QByteArray> m_buffers;   // 每个连接的请求缓冲（一个请求只读一次）
};
