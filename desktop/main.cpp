#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QTimer>

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setOrganizationName(QStringLiteral("vital-cloud"));
    QGuiApplication::setApplicationName(QStringLiteral("vital-desktop"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("vital-desktop · 照护端上位机（Qt Quick）"));
    parser.addHelpOption();
    parser.addOption(QCommandLineOption(QStringList{QStringLiteral("a"), QStringLiteral("api")},
                                        QStringLiteral("云端 HTTP 地址（默认 http://127.0.0.1:8080）"),
                                        QStringLiteral("url"), QStringLiteral("http://127.0.0.1:8080")));
    parser.addOption(QCommandLineOption(QStringLiteral("device"),
                                        QStringLiteral("设备号（默认 device001）"),
                                        QStringLiteral("id"), QStringLiteral("device001")));
    parser.process(app);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("initialApiBase"),
                                             parser.value(QStringLiteral("api")));
    engine.rootContext()->setContextProperty(QStringLiteral("initialDevice"),
                                             parser.value(QStringLiteral("device")));

    engine.loadFromModule(QStringLiteral("VitalDesktop"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty())
        return -1;

    // 开发自测：VITAL_DESKTOP_SHOT=<png 路径> → 窗口出来 2.5 秒抓一张图然后退出
    const QString shotPath = qEnvironmentVariable("VITAL_DESKTOP_SHOT");
    if (!shotPath.isEmpty()) {
        QTimer::singleShot(2500, &app, [&engine, shotPath]() {
            if (auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                win->grabWindow().save(shotPath);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
