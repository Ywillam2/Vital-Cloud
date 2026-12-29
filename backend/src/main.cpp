#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QStringList>

#include "alertengine.h"
#include "alertnotifier.h"
#include "appconfig.h"
#include "baselineservice.h"
#include "databasemanager.h"
#include "httpserver.h"
#include "ingestservice.h"
#include "maintenanceservice.h"
#include "mqttservice.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("vital-cloud"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.3.0"));

    // 日志格式：[时间] 内容
    qSetMessagePattern(QStringLiteral("[%{time yyyy-MM-dd HH:mm:ss}] %{message}"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "慢性病居家监测 · 云端服务：MQTT 订阅 → 解析校验 → MySQL 入库 → 个体化基线/预警引擎 → HTTP 接口"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption(QCommandLineOption(
        QStringList{QStringLiteral("c"), QStringLiteral("config")},
        QStringLiteral("配置文件路径（默认：exe 同目录 config.json，再退到源码目录 backend/config.json）"),
        QStringLiteral("path")));
    parser.process(app);

    // ---------- 1. 读配置 ----------
    AppConfig config;
    QString error;
    const QString configHint = parser.value(QStringLiteral("config"));
    if (!loadAppConfig(configHint, config, &error)) {
        qCritical().noquote() << QStringLiteral("配置加载失败：%1").arg(error);
        return 1;
    }
    qInfo().noquote() << QStringLiteral("配置已加载（MQTT %1:%2，MySQL %3:%4/%5，HTTP 端口 %6）")
                             .arg(config.mqtt.host).arg(config.mqtt.port)
                             .arg(config.mysql.host).arg(config.mysql.port).arg(config.mysql.database)
                             .arg(config.http.port);

    // ---------- 2. 连数据库 ----------
    DatabaseManager database(config.mysql);
    if (!database.open(&error)) {
        qCritical().noquote() << error;
        return 2;
    }
    qInfo().noquote() << QStringLiteral("MySQL 已连接：%1:%2 / %3")
                             .arg(config.mysql.host).arg(config.mysql.port).arg(config.mysql.database);

    // ---------- 3. 起 HTTP 查询接口 ----------
    HttpApiServer http(&database, config.onlineWindowSec);
    if (!http.listen(config.http.host, static_cast<quint16>(config.http.port), &error)) {
        qCritical().noquote() << error;
        return 3;
    }
    const QString shownHost = (config.http.host == QLatin1String("0.0.0.0"))
                                  ? QStringLiteral("127.0.0.1")
                                  : config.http.host;
    qInfo().noquote() << QStringLiteral("HTTP 查询接口已监听：http://%1:%2/api/health")
                             .arg(shownHost).arg(http.serverPort());

    // ---------- 4. 预警引擎（个体化基线定时分析 + 动态阈值判定 + 通知调度） ----------
    IngestService ingest(&database);
    BaselineService baselines(&database, config.alert);
    AlertEngine alertEngine(&database, &baselines, config.alert);
    QObject::connect(&ingest, &IngestService::recordStored, &alertEngine, &AlertEngine::evaluate);

    if (config.alert.enabled) {
        baselines.start();
        if (config.alert.risk.enabled) {
            const RiskConfig &r = config.alert.risk;
            qInfo().noquote() << QStringLiteral("预警引擎已启用（v0.7 联合判定）：基线每 %1 秒刷新一次，kSingle=%2，kJoint=%3，gammaV=%4，L-of-Q=%5/%6，静息门控=%7，V_k=%8，联合=%9，冷却 %10 秒")
                                     .arg(config.alert.analysisIntervalSec).arg(r.kSingle).arg(r.kJoint).arg(r.gammaV)
                                     .arg(r.gateL).arg(r.gateQ).arg(r.restGate ? QStringLiteral("开") : QStringLiteral("关"))
                                     .arg(r.useVolatility ? QStringLiteral("开") : QStringLiteral("关"))
                                     .arg(r.useJoint ? QStringLiteral("开") : QStringLiteral("关"))
                                     .arg(config.alert.cooldownSec);
        } else {
            qInfo().noquote() << QStringLiteral("预警引擎已启用（v0.4 逐指标阈值）：基线每 %1 秒刷新一次，kSigma=%2，连续 %3 次越界报警，冷却 %4 秒")
                                     .arg(config.alert.analysisIntervalSec).arg(config.alert.kSigma)
                                     .arg(config.alert.persistCount).arg(config.alert.cooldownSec);
        }
    } else {
        qInfo().noquote() << QStringLiteral("预警引擎未启用（config.json 的 alert.enabled=false）");
    }

    // ---------- 4.5 数据维护（定期清理过期原始记录） ----------
    MaintenanceService maintenance(&database, config.retention);
    if (config.retention.enabled) {
        maintenance.start();
        qInfo().noquote() << QStringLiteral("数据清理已启用：原始记录保留 %1 天，拒收留底保留 %2 天，每 %3 秒检查一次")
                                 .arg(config.retention.rawDays).arg(config.retention.rejectDays)
                                 .arg(config.retention.checkIntervalSec);
    }

    // ---------- 5. 接入 MQTT（上行入库 + 下行预警通知） ----------
    MqttService mqtt(config.mqtt);
    AlertNotifier notifier(&mqtt, config.alert);
    QObject::connect(&mqtt, &MqttService::messageReceived, &ingest, &IngestService::handleMessage);
    QObject::connect(&alertEngine, &AlertEngine::alertRaised, &notifier, &AlertNotifier::onAlertRaised);

    qInfo().noquote() << QStringLiteral("订阅主题：%1（QoS %2）").arg(config.mqtt.topicFilter).arg(config.mqtt.qos);
    mqtt.start();

    // ---------- 6. 退出时收尾 ----------
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [&mqtt, &baselines, &maintenance, &database]() {
        maintenance.stop();
        baselines.stop();
        mqtt.stop();
        database.close();
        qInfo().noquote() << QStringLiteral("vital-cloud 已退出");
    });

    return app.exec();
}
