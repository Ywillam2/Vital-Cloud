// vital-sim —— 便携式监测仪模拟器
// 不依赖真实板子：按固定间隔向 MQTT 主题 vital/{deviceId}/up 发布模拟生命体征，
// 报文格式与真机固件要发的完全一致，用来跑通「设备 → Broker → 云端 → 数据库 → 查询接口」。
//
// 用法示例：
//   vital-sim.exe                                   默认 device001，每 5 秒一条，正常波动
//   vital-sim.exe --device device002 --interval 3
//   vital-sim.exe --scenario exacerbation --count 100   前 60 条正常，之后 30 条内逐渐恶化（给预警算法做测试）
//   vital-sim.exe --scenario noisy --count 30          夹杂越界值和畸形报文（测试拒收）

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMqttClient>
#include <QMqttSubscription>
#include <QMqttTopicFilter>
#include <QMqttTopicName>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <random>

namespace {

QString errorText(QMqttClient::ClientError error)
{
    switch (error) {
    case QMqttClient::NoError:                 return QStringLiteral("无错误");
    case QMqttClient::InvalidProtocolVersion:  return QStringLiteral("MQTT 协议版本不被 Broker 接受");
    case QMqttClient::IdRejected:              return QStringLiteral("ClientId 被 Broker 拒绝");
    case QMqttClient::ServerUnavailable:       return QStringLiteral("Broker 不可用");
    case QMqttClient::BadUsernameOrPassword:   return QStringLiteral("用户名或密码错误");
    case QMqttClient::NotAuthorized:           return QStringLiteral("未授权（检查账号与 ACL 权限）");
    case QMqttClient::TransportInvalid:        return QStringLiteral("网络传输错误（地址或端口不可达）");
    case QMqttClient::ProtocolViolation:       return QStringLiteral("协议违规");
    case QMqttClient::UnknownError:            return QStringLiteral("未知错误");
    case QMqttClient::Mqtt5SpecificError:      return QStringLiteral("MQTT5 特定错误");
    }
    return QStringLiteral("未知错误");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("vital-sim"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    qSetMessagePattern(QStringLiteral("[%{time yyyy-MM-dd HH:mm:ss}] %{message}"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "便携式监测仪模拟器：向 MQTT 主题 vital/{deviceId}/up 发布模拟生命体征。\n"
        "场景：normal 正常波动 / exacerbation 逐渐恶化 / noisy 夹杂越界值与坏报文"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption(QCommandLineOption(QStringLiteral("host"), QStringLiteral("Broker 地址"), QStringLiteral("host"), QStringLiteral("127.0.0.1")));
    parser.addOption(QCommandLineOption(QStringLiteral("port"), QStringLiteral("Broker 端口"), QStringLiteral("port"), QStringLiteral("1883")));
    parser.addOption(QCommandLineOption(QStringLiteral("user"), QStringLiteral("MQTT 用户名（Broker 关闭匿名后填设备账号，如 device001）"), QStringLiteral("user"), QString()));
    parser.addOption(QCommandLineOption(QStringLiteral("pass"), QStringLiteral("MQTT 密码"), QStringLiteral("pass"), QString()));
    parser.addOption(QCommandLineOption(QStringLiteral("device"), QStringLiteral("设备编号"), QStringLiteral("id"), QStringLiteral("device001")));
    parser.addOption(QCommandLineOption(QStringLiteral("interval"), QStringLiteral("发布间隔（秒）"), QStringLiteral("sec"), QStringLiteral("5")));
    parser.addOption(QCommandLineOption(QStringLiteral("count"), QStringLiteral("发布条数，0 表示一直发"), QStringLiteral("n"), QStringLiteral("0")));
    parser.addOption(QCommandLineOption(QStringLiteral("scenario"), QStringLiteral("场景：normal / exacerbation / noisy"), QStringLiteral("name"), QStringLiteral("normal")));
    parser.process(app);

    // ---------- 参数校验 ----------
    bool ok = false;
    const int port = parser.value(QStringLiteral("port")).toInt(&ok);
    if (!ok || port < 1 || port > 65535) {
        qCritical().noquote() << QStringLiteral("--port 必须是 1~65535 的整数");
        return 1;
    }
    int intervalSec = parser.value(QStringLiteral("interval")).toInt(&ok);
    if (!ok || intervalSec < 1 || intervalSec > 2000000) {
        qCritical().noquote() << QStringLiteral("--interval 必须是 1 ~ 2000000 之间的整数（单位：秒）");
        return 1;
    }
    const qint64 count = parser.value(QStringLiteral("count")).toLongLong(&ok);
    if (!ok || count < 0) {
        qCritical().noquote() << QStringLiteral("--count 必须是非负整数（0 表示一直发）");
        return 1;
    }
    const QString scenario = parser.value(QStringLiteral("scenario"));
    if (scenario != QLatin1String("normal") && scenario != QLatin1String("exacerbation")
        && scenario != QLatin1String("noisy")) {
        qCritical().noquote() << QStringLiteral("--scenario 只能是 normal / exacerbation / noisy");
        return 1;
    }
    const QString deviceId = parser.value(QStringLiteral("device")).trimmed();
    static const QRegularExpression deviceIdRegex(QStringLiteral("^[A-Za-z0-9_-]{1,32}$"));
    if (!deviceIdRegex.match(deviceId).hasMatch()) {
        qCritical().noquote() << QStringLiteral("--device 只能包含字母、数字、下划线、连字符，长度 1~32：%1").arg(deviceId);
        return 1;
    }
    const QString host = parser.value(QStringLiteral("host")).trimmed();
    const QString topic = QStringLiteral("vital/%1/up").arg(deviceId);
    const QString statusTopic = QStringLiteral("vital/%1/status").arg(deviceId);   // LWT 在线状态主题

    // ---------- MQTT 客户端 ----------
    QMqttClient client;
    client.setHostname(host);
    client.setPort(static_cast<quint16>(port));
    client.setClientId(QStringLiteral("sim-%1-%2").arg(deviceId).arg(QRandomGenerator::global()->bounded(100000)));
    client.setKeepAlive(30);
    // LWT 遗嘱：异常断开（关窗口 / 掉线）时由 Broker 代为发布 offline；正常连上后主动发 online
    client.setWillTopic(statusTopic);
    client.setWillMessage(QByteArrayLiteral("offline"));
    client.setWillQoS(1);
    client.setWillRetain(true);
    if (!parser.value(QStringLiteral("user")).isEmpty()) {
        client.setUsername(parser.value(QStringLiteral("user")));
        client.setPassword(parser.value(QStringLiteral("pass")));
    }

    // ---------- 数据生成 ----------
    std::mt19937 gen(std::random_device{}());
    std::normal_distribution<double> gauss(0.0, 1.0);
    auto noise = [&gen, &gauss](double sigma) { return gauss(gen) * sigma; };

    qint64 seq = 0;                 // 已生成（发布）的条数
    bool done = false;

    QTimer pubTimer;
    pubTimer.setInterval(intervalSec * 1000);

    auto publishSample = [&]() {
        const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
        ++seq;

        // 基线 + 缓慢节律性波动 + 随机噪声
        double hr = 72.0 + 3.0 * std::sin(static_cast<double>(seq) / 8.0) + noise(2.5);
        double spo2 = 97.0 + noise(0.6);
        double resp = 15.0 + 1.0 * std::sin(static_cast<double>(seq) / 5.0) + noise(1.0);
        double temp = 36.5 + noise(0.15);

        if (scenario == QLatin1String("exacerbation")) {
            // 前 60 条正常（给个体化基线留足建立时间），随后 30 条内逐渐恶化：
            // 血氧下降、心率代偿性升高、呼吸加快、低热
            const double p = std::clamp((static_cast<double>(seq) - 60.0) / 30.0, 0.0, 1.0);
            spo2 -= 9.0 * p;
            hr += 28.0 * p;
            resp += 9.0 * p;
            temp += 0.9 * p;
        }

        int hrOut = static_cast<int>(std::lround(hr));
        int spo2Out = static_cast<int>(std::lround(spo2));
        int respOut = static_cast<int>(std::lround(resp));
        double tempOut = std::round(temp * 10.0) / 10.0;

        // noisy 场景①：每 12 条掺一条越界值（模拟电极接触不良 / 运动伪迹），云端应拒收
        if (scenario == QLatin1String("noisy") && seq % 12 == 0) {
            // 注意用 (seq / 12) % 4 取四种伪迹，不能用 seq % 4——12 是 4 的倍数，永远只会落到第 0 种
            switch ((seq / 12) % 4) {
            case 0: hrOut = 0; break;
            case 1: spo2Out = 130; break;
            case 2: respOut = 3; break;
            default: tempOut = 45.0; break;
            }
        }

        // noisy 场景②：每 17 条掺一条畸形报文（模拟固件 bug），云端应拒收
        if (scenario == QLatin1String("noisy") && seq % 17 == 0) {
            const QByteArray bad = QByteArrayLiteral("{\"ts\":") + QByteArray::number(nowSec)
                                   + QByteArrayLiteral(",\"spo2\":\"ninety\"}");
            client.publish(QMqttTopicName(topic), bad, 1);
            qInfo().noquote() << QStringLiteral("[发布·坏报文 #%1] %2 %3")
                                     .arg(seq).arg(topic, QString::fromUtf8(bad));
            return;
        }

        QJsonObject o;
        o.insert(QStringLiteral("msgId"), QStringLiteral("%1-%2").arg(deviceId).arg(QDateTime::currentMSecsSinceEpoch()));
        o.insert(QStringLiteral("ts"), nowSec);
        o.insert(QStringLiteral("hr"), hrOut);
        o.insert(QStringLiteral("spo2"), spo2Out);
        o.insert(QStringLiteral("resp"), respOut);
        o.insert(QStringLiteral("temp"), tempOut);
        o.insert(QStringLiteral("activity"), QStringLiteral("still"));
        o.insert(QStringLiteral("battery"), qMax(0, 100 - static_cast<int>(seq / 60)));

        const QByteArray payload = QJsonDocument(o).toJson(QJsonDocument::Compact);
        client.publish(QMqttTopicName(topic), payload, 1);
        qInfo().noquote() << QStringLiteral("[发布 #%1] %2 %3").arg(seq).arg(topic, QString::fromUtf8(payload));
    };

    // 发布一条；如果已达到 --count 条就安排退出，返回 false 表示不用再启动定时器
    auto publishAndCheckDone = [&]() -> bool {
        publishSample();
        if (count > 0 && seq >= count) {
            done = true;
            pubTimer.stop();
            qInfo().noquote() << QStringLiteral("[模拟] 已发布 %1 条，0.5 秒后断开退出").arg(seq);
            QTimer::singleShot(500, &app, [&]() {
                client.publish(QMqttTopicName(statusTopic), QByteArrayLiteral("offline"), 1, true);
                QTimer::singleShot(200, &app, [&]() {
                    client.disconnectFromHost();
                    app.quit();
                });
            });
            return false;
        }
        return true;
    };

    QObject::connect(&pubTimer, &QTimer::timeout, &app, [&]() { publishAndCheckDone(); });

    QObject::connect(&client, &QMqttClient::connected, &app, [&]() {
        qInfo().noquote() << QStringLiteral("[MQTT] 已连接 %1:%2，开始向 %3 发布（场景=%4，间隔=%5 秒）")
                                 .arg(host).arg(port).arg(topic, scenario).arg(intervalSec);
        client.publish(QMqttTopicName(statusTopic), QByteArrayLiteral("online"), 1, true);   // 上线状态
        // v0.9：订阅云端指令主题 cmd/{deviceId}/req（收到后执行并回 cmd/{deviceId}/ack）
        client.subscribe(QMqttTopicFilter(QStringLiteral("cmd/%1/req").arg(deviceId)), 1);
        if (done)
            return;
        if (publishAndCheckDone())
            pubTimer.start();
    });

    QObject::connect(&client, &QMqttClient::errorChanged, &app, [](QMqttClient::ClientError error) {
        if (error == QMqttClient::NoError)
            return;
        qWarning().noquote() << QStringLiteral("[MQTT] 错误：%1（代码 %2）")
                                    .arg(errorText(error)).arg(static_cast<int>(error));
    });

    // 连接失败或中途断开：一律 5 秒后重连（重连成功后从 connected 信号继续发布）
    QObject::connect(&client, &QMqttClient::stateChanged, &app, [&](QMqttClient::ClientState state) {
        if (state != QMqttClient::Disconnected || done)
            return;
        pubTimer.stop();
        qWarning().noquote() << QStringLiteral("[MQTT] 当前未连接，5 秒后重连 %1:%2 ...").arg(host).arg(port);
        QTimer::singleShot(5000, &app, [&]() {
            if (!done)
                client.connectToHost();
        });
    });

    // ---------- v0.9 云端指令：收到 cmd/{deviceId}/req → 执行 → 回 cmd/{deviceId}/ack ----------
    auto publishAck = [&](const QString &cmdId, bool ok, const QString &detail) {
        QJsonObject state;
        state.insert(QStringLiteral("interval"), intervalSec);
        QJsonObject ack;
        ack.insert(QStringLiteral("cmdId"), cmdId);
        ack.insert(QStringLiteral("status"), ok ? QStringLiteral("ok") : QStringLiteral("failed"));
        ack.insert(QStringLiteral("detail"), detail);
        ack.insert(QStringLiteral("state"), state);
        ack.insert(QStringLiteral("ts"), QDateTime::currentSecsSinceEpoch());
        client.publish(QMqttTopicName(QStringLiteral("cmd/%1/ack").arg(deviceId)),
                       QJsonDocument(ack).toJson(QJsonDocument::Compact), 1);
        qInfo().noquote() << QStringLiteral("[指令回执] cmdId=%1 %2 %3")
                                 .arg(cmdId, ok ? QStringLiteral("ok") : QStringLiteral("failed"), detail);
    };

    QObject::connect(&client, &QMqttClient::messageReceived, &app,
                     [&](const QByteArray &message, const QMqttTopicName &msgTopic) {
                         const QString name = msgTopic.name();
                         if (!name.endsWith(QLatin1String("/req"))
                             || !name.startsWith(QStringLiteral("cmd/%1/").arg(deviceId)))
                             return;
                         const QJsonDocument doc = QJsonDocument::fromJson(message);
                         if (!doc.isObject())
                             return;
                         const QJsonObject o = doc.object();
                         const QString cmdId = o.value(QStringLiteral("cmdId")).toString();
                         const QString type = o.value(QStringLiteral("type")).toString();
                         if (cmdId.isEmpty()) {
                             qWarning().noquote() << QStringLiteral("[指令] 收到的指令缺 cmdId，忽略");
                             return;
                         }
                         if (type == QLatin1String("set_interval")) {
                             const int v = o.value(QStringLiteral("params"))
                                               .toObject()
                                               .value(QStringLiteral("interval"))
                                               .toInt();
                             if (v >= 1 && v <= 3600) {
                                 intervalSec = v;
                                 pubTimer.setInterval(v * 1000);
                                 publishAck(cmdId, true,
                                            QStringLiteral("上报间隔已改为 %1 秒（仅本次通电有效）").arg(v));
                             } else {
                                 publishAck(cmdId, false, QStringLiteral("interval 超出 1~3600 秒，拒绝执行"));
                             }
                         } else if (type == QLatin1String("report_now")) {
                             publishSample();
                             publishAck(cmdId, true, QStringLiteral("已立即采样并上报一次"));
                         } else if (type == QLatin1String("ping")) {
                             publishAck(cmdId, true, QStringLiteral("pong"));
                         } else {
                             publishAck(cmdId, false, QStringLiteral("不支持的指令类型：%1").arg(type));
                         }
                     });

    qInfo().noquote() << QStringLiteral("[MQTT] 正在连接 %1:%2 ...").arg(host).arg(port);
    client.connectToHost();

    return app.exec();
}
