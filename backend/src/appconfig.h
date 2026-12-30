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
    QString ackFilter = QStringLiteral("cmd/+/ack");            // v0.9 指令回执（设备 → 云端），留空则忽略
    QString qualityFilter = QStringLiteral("vital/+/quality");  // v0.9 设备硬件状态（未佩戴/传感器故障），留空则忽略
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

// v0.7 联合判定参数（config.json 的 alert.risk 段，对应《数学公式.md》§4–§5）
struct RiskConfig {
    bool enabled = false;        // true = 联合判定（单侧方向 Z + V_k + R_k + L-of-Q）；false = 旧版逐指标阈值判定
    bool restGate = true;        // true = activity 为活动段（walk 等）的样本不参与判定
    bool useVolatility = true;   // 条件③ + R_k 里的 V_k 项（需 risk.enabled）
    bool useJoint = true;        // 条件② R_k > kJoint
    double kSingle = 3.0;        // 条件① 单指标 Z > kSingle（或绝对红线）
    double kJoint = 1.5;         // 条件② R_k > kJoint（2026-12-29 对比实验择优：原 2.0）
    double kMild = 1.0;          // 条件③ 要求 Z > kMild
    double gammaV = 1.2;         // 条件③ V_k > gammaV（对比实验择优：原 1.5）
    double eta = 0.5;            // R_k 里波动失稳项权重 η
    double weightSpo2 = 0.45;    // R_k 权重（建议合计 = 1）
    double weightHr = 0.25;
    double weightResp = 0.15;
    double weightTemp = 0.15;
    int vShortHours = 12;        // V_k 短窗（小时）
    int vLongHours = 168;        // V_k 长窗（小时，7 天）
    double sigmaMinSpo2 = 0.5;   // V_k 里每小时标准差的下限（防除零/过度敏感）
    double sigmaMinHr = 2.0;
    double sigmaMinResp = 1.0;
    double sigmaMinTemp = 0.1;
    double spo2Red = 88.0;       // 绝对红线：静息 SpO2 < 88%
    double tempRed = 38.5;       // 绝对红线：Temp ≥ 38.5℃
    int gateL = 4;               // L-of-Q 门控：最近 gateQ 个有效样本里 ≥ gateL 个异常才报警（择优：4-of-5）
    int gateQ = 5;               // （gateL == gateQ == persistCount 时等价于"连续 N 次"）

    double weightFor(const QString &metric) const
    {
        if (metric == QLatin1String("spo2")) return weightSpo2;
        if (metric == QLatin1String("hr"))   return weightHr;
        if (metric == QLatin1String("resp")) return weightResp;
        if (metric == QLatin1String("temp")) return weightTemp;
        return 0.0;
    }
    double sigmaMinFor(const QString &metric) const
    {
        if (metric == QLatin1String("spo2")) return sigmaMinSpo2;
        if (metric == QLatin1String("hr"))   return sigmaMinHr;
        if (metric == QLatin1String("resp")) return sigmaMinResp;
        if (metric == QLatin1String("temp")) return sigmaMinTemp;
        return 0.0;
    }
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

    // —— v0.7 联合判定（alert.risk 段）——
    RiskConfig risk;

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

// v0.9 云端指令服务（config.json 的 "command" 段）
struct CommandConfig {
    bool enabled = true;
    int timeoutSec = 15;          // 下发后多久没收到设备回执（cmd/{id}/ack）算超时
};

// v0.9 数据超时看门狗（config.json 的 "watchdog" 段）：
// 比 LWT（连接断没断）再深一层——连着但不发数据也算失联
struct WatchdogConfig {
    bool enabled = true;
    int timeoutSec = 30;          // 超过多少秒没收到该设备的有效数据 → 判失联（需检修）
    int checkIntervalSec = 5;     // 多久扫描一次
};

struct AppConfig {
    MqttConfig mqtt;
    MysqlConfig mysql;
    HttpConfig http;
    AlertConfig alert;
    RetentionConfig retention;
    CommandConfig command;
    WatchdogConfig watchdog;
    int onlineWindowSec = 120;   // 超过多少秒没收到数据算“离线”
};

// 读取并校验配置文件。
// pathHint 为空时按以下顺序查找：
//   VITAL_CLOUD_CONFIG 环境变量 → exe 同目录 config.json → 当前目录 config.json
//   → 源码目录 backend/config.json（开发期回退）
// 成功返回 true；失败返回 false 并在 error 中给出中文原因。
bool loadAppConfig(const QString &pathHint, AppConfig &out, QString *error);
