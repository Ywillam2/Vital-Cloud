#pragma once

#include <QString>

// ---------- 配置结构（与 config.json 一一对应） ----------

struct MqttConfig {
    QString host = QStringLiteral("127.0.0.1");
    int port = 1883;
    QString username;
    QString password;
    QString clientId = QStringLiteral("vital-cloud-backend");
    QString topicFilter = QStringLiteral("vital/+/up");
    QString statusFilter = QStringLiteral("vital/+/status");   // 设备在线/离线状态（LWT），留空则忽略
    int qos = 1;              // 0 / 1 / 2
    int keepAliveSec = 60;
};

struct MysqlConfig {
    // 驱动选择：auto = 有 QMYSQL 就用 QMYSQL，没有就退回 QODBC
    //           QMYSQL = Qt 原生 MySQL 驱动（需自行编译插件，官方 Windows 包不自带）
    //           QODBC  = Qt 自带 ODBC 驱动 + MySQL Connector/ODBC
    QString driver = QStringLiteral("auto");
    QString odbcDriver;   // 可选：ODBC 驱动的完整名称（如 "MySQL ODBC 8.0 Unicode Driver"），留空则自动挨个尝试
    QString host = QStringLiteral("127.0.0.1");
    int port = 3306;
    QString database = QStringLiteral("vital_cloud");
    QString username = QStringLiteral("vital");
    QString password;
};

struct HttpConfig {
    QString host = QStringLiteral("0.0.0.0");
    int port = 8080;
};

// 某个指标的一个区间（用于人群通用阈值、危急值）
struct MetricRange {
    double low = 0.0;
    double high = 0.0;
};

// 预警引擎配置（config.json 的 "alert" 段）
struct AlertConfig {
    bool enabled = true;

    // —— 定时分析（个体化基线） ——
    int analysisIntervalSec = 30;   // 多久重算一次基线
    int windowHours = 168;          // 基线取样窗口：最近多少小时
    int minSamples = 20;            // 至少多少条有效样本才启用个体化阈值
    int maxSamples = 5000;          // 每个指标最多取多少条最新样本参与计算
    double kSigma = 3.0;            // 动态阈值 = 基线中心 ± kSigma × 波动度
    double ewmaAlpha = 0.0;         // EWMA 平滑系数 α：0=自动（2/(n+1)，等效跨度 n），否则用给定值
    // 波动度下限（防止样本过于“整齐”导致阈值过窄）
    double minSpreadHr = 3.0;
    double minSpreadSpo2 = 0.8;
    double minSpreadResp = 1.0;
    double minSpreadTemp = 0.15;

    // —— 个体化基线还没建立时的兜底：人群通用参考阈值 ——
    MetricRange populationHr{50, 110};
    MetricRange populationSpo2{90, 100};
    MetricRange populationResp{8, 30};
    MetricRange populationTemp{35.5, 37.5};

    // —— 危急值：命中直接判 3 级（严重），不依赖基线 ——
    MetricRange criticalHr{40, 150};
    MetricRange criticalSpo2{85, 100};
    MetricRange criticalResp{6, 40};
    MetricRange criticalTemp{35.0, 39.5};

    // —— 判定策略 ——
    int persistCount = 3;           // 连续多少次越界才真正预警（防单次伪迹误报）
    int cooldownSec = 300;          // 同一设备同一指标的预警冷却期（期间不重复报警，级别升高除外）
    QString notifyTopic = QStringLiteral("alert/{deviceId}/notify");   // 预警下发主题模板

    double minSpreadFor(const QString &metric) const
    {
        if (metric == QLatin1String("hr"))   return minSpreadHr;
        if (metric == QLatin1String("spo2")) return minSpreadSpo2;
        if (metric == QLatin1String("resp")) return minSpreadResp;
        if (metric == QLatin1String("temp")) return minSpreadTemp;
        return 0.0;
    }
    MetricRange populationFor(const QString &metric) const
    {
        if (metric == QLatin1String("hr"))   return populationHr;
        if (metric == QLatin1String("spo2")) return populationSpo2;
        if (metric == QLatin1String("resp")) return populationResp;
        if (metric == QLatin1String("temp")) return populationTemp;
        return MetricRange{};
    }
    MetricRange criticalFor(const QString &metric) const
    {
        if (metric == QLatin1String("hr"))   return criticalHr;
        if (metric == QLatin1String("spo2")) return criticalSpo2;
        if (metric == QLatin1String("resp")) return criticalResp;
        if (metric == QLatin1String("temp")) return criticalTemp;
        return MetricRange{};
    }
};

// 数据清理配置（config.json 的 "retention" 段）：防止原始表无限增长
struct RetentionConfig {
    bool enabled = true;
    int rawDays = 90;             // vital_record 原始记录保留天数
    int rejectDays = 30;          // vital_reject 拒收留底保留天数
    int checkIntervalSec = 3600;  // 多久检查一次
};

struct AppConfig {
    MqttConfig mqtt;
    MysqlConfig mysql;
    HttpConfig http;
    AlertConfig alert;
    RetentionConfig retention;
    int onlineWindowSec = 120;   // 超过多少秒没收到数据算“离线”
};

// 读取并校验配置文件。
// pathHint 为空时按以下顺序查找：
//   VITAL_CLOUD_CONFIG 环境变量 → exe 同目录 config.json → 当前目录 config.json
//   → 源码目录 backend/config.json（开发期回退）
// 成功返回 true；失败返回 false 并在 error 中给出中文原因。
bool loadAppConfig(const QString &pathHint, AppConfig &out, QString *error);
