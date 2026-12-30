#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QString>
#include <QStringList>
#include <QVector>

#include "alertevent.h"
#include "appconfig.h"
#include "baseline.h"
#include "vitalrecord.h"

// MySQL 数据访问层：只管 SQL，不依赖 MQTT / HTTP。
// 所有方法返回 false 时，error 里是可直接打印的说明。
class DatabaseManager
{
public:
    enum class InsertResult { Inserted, Duplicate, Error };

    explicit DatabaseManager(const MysqlConfig &config);
    ~DatabaseManager();

    DatabaseManager(const DatabaseManager &) = delete;
    DatabaseManager &operator=(const DatabaseManager &) = delete;

    bool open(QString *error);
    void close();
    bool isOpen() const;

    // 写入一条通过校验的记录；同 (device_id, ts) 已存在时返回 Duplicate（不报错）
    InsertResult insertVitalRecord(const VitalRecord &record, const QString &rawJson, QString *error);

    // 拒收报文留底
    bool insertReject(const QString &deviceId, const QString &topic, const QByteArray &payload,
                      const QString &reason, QString *error);

    // 登记设备 / 刷新最近活跃时间
    bool touchDevice(const QString &deviceId, qint64 ts, QString *error);

    // ---------- 查询接口（返回 JSON 形态，直接给 HTTP 层用） ----------
    // 设备列表：[{deviceId, displayName, lastSeenTs, lastSeenAt, statusUpdatedAt, online,
    //            hwState, hwStateTs, hwStateAt, dataAgeSec, stale}]
    //   stale = 最近 dataTimeoutSec 秒内没有收到有效数据（看门狗口径，和 LWT 的 online 是两回事）
    bool queryDevices(int onlineWindowSec, int dataTimeoutSec, QJsonArray &rows, QString *error);
    // 设备在线状态（由 MQTT 状态主题 vital/{deviceId}/status 维护）；设备不存在时自动建一行
    bool setDeviceOnline(const QString &deviceId, bool online, QString *error);
    // 修改设备备注名；found=false 表示设备不存在
    bool renameDevice(const QString &deviceId, const QString &displayName, bool &found, QString *error);
    // v0.9 设备硬件状态（vital/{deviceId}/quality）：ok / finger_off / sensor_fault；设备不存在时自动建一行
    bool setDeviceHwState(const QString &deviceId, const QString &state, qint64 ts, QString *error);
    // v0.9 读该设备最近一次硬件状态（未上报过则 state 为空串）
    bool queryDeviceHwState(const QString &deviceId, QString &state, QString *error);
    // 设备是否已登记（POST /api/cmd 校验用）
    bool deviceExists(const QString &deviceId, bool &exists, QString *error);
    // 最近被拒收的报文（deviceId 为空=所有设备）
    bool queryRejects(const QString &deviceId, int limit, QJsonArray &rows, QString *error);
    // 最近 hours 小时按拒收原因汇总：[{reason, count}]
    bool queryRejectStats(int hours, QJsonArray &rows, QString *error);
    // 最新一条记录；found=false 表示该设备还没有数据
    bool queryLatest(const QString &deviceId, QJsonObject &recordJson, bool &found, QString *error);
    // 时间范围 [fromTs, toTs]（Unix 秒）内最近 limit 条，按时间升序返回
    bool queryHistory(const QString &deviceId, qint64 fromTs, qint64 toTs, int limit,
                      QJsonArray &rows, QString *error);
    // 从 fromTs 起的聚合统计：{count, hr:{avg,min,max}, spo2:{...}, resp:{...}, temp:{...}}
    bool queryStats(const QString &deviceId, qint64 fromTs, QJsonObject &stats, QString *error);

    // ---------- 小时汇总（v0.3 数据量治理） ----------
    // 一条记录入库后调用：把各指标分别累加进所在小时桶（avg / min / max / count 增量维护）
    bool addHourlySamples(const VitalRecord &record, QString *error);
    // 取某设备某指标在时间窗内的小时均值序列（按 bucket_ts 升序），minTs/maxTs 为首/末桶的 bucket_ts
    bool queryHourlySamples(const QString &deviceId, const QString &metric, qint64 fromTs,
                            QVector<double> &values, qint64 &minTs, qint64 &maxTs, QString *error);
    // 小时汇总区间查询（/api/vital/hourly 用）
    bool queryHourlyRange(const QString &deviceId, qint64 fromTs, qint64 toTs,
                          QJsonArray &rows, QString *error);
    // 日级汇总（v0.4）：写入时增量维护，按本地日历日归桶；/api/vital/daily 用
    bool addDailySamples(const VitalRecord &record, QString *error);
    bool queryDailyRange(const QString &deviceId, qint64 fromTs, qint64 toTs,
                         QJsonArray &rows, QString *error);

    // ---------- 数据清理（定期删除过期数据） ----------
    // DELETE ... WHERE ts < cutoffTs LIMIT batchLimit（一次最多删 batchLimit 行），deleted 回填删除行数
    bool deleteOldRecords(qint64 cutoffTs, int batchLimit, int *deleted, QString *error);
    // 删除 days 天以前的 vital_reject
    bool deleteOldRejects(int days, int batchLimit, int *deleted, QString *error);

    // ---------- 个体化基线（定时分析用） ----------
    // 所有已登记设备的编号
    bool queryDeviceIds(QStringList &ids, QString *error);
    // 取某设备某指标最近 maxSamples 条非空样本（时间正序），并给出最早/最晚 ts
    bool queryMetricSamples(const QString &deviceId, const QString &metric, qint64 fromTs, int maxSamples,
                            QVector<double> &values, qint64 &minTs, qint64 &maxTs, QString *error);
    // v0.7：取 [fromTs, toTs) 内某指标带时间戳的原始样本（时间正序，最多取最新 maxSamples 条）。
    // restOnly=true 时排除活动段（activity 为 walk / running / moving / active / exercise 等）
    bool queryMetricSamplesWithTs(const QString &deviceId, const QString &metric, qint64 fromTs, qint64 toTs,
                                  int maxSamples, bool restOnly, QVector<qint64> &stamps,
                                  QVector<double> &values, QString *error);
    // 写入/更新一条基线（device_baseline 表）
    bool upsertBaseline(const Baseline &baseline, QString *error);
    // 基线列表：[{deviceId, metric, sampleCount, center, spread, lowLimit, highLimit, personalized, ...}]
    bool queryBaselines(const QString &deviceId, QJsonArray &rows, QString *error);

    // ---------- 预警事件 ----------
    // 写入一条预警事件，idOut 回填自增主键
    bool insertAlert(const AlertEvent &event, qint64 *idOut, QString *error);
    // 最近的预警事件（按时间倒序）；deviceId 为空表示所有设备
    bool queryAlerts(const QString &deviceId, int limit, QJsonArray &rows, QString *error);
    // 确认（已读）某条预警；found=false 表示 id 不存在
    bool acknowledgeAlert(qint64 id, bool &found, bool &alreadyAcknowledged, QString *error);

    // ---------- 控制指令（v0.9：云端 → 设备，cmd/{id}/req 与 cmd/{id}/ack） ----------
    // 记录一条已下发的指令（status='sent'，sent_at=NOW(3)）
    bool insertCommand(const QString &cmdId, const QString &deviceId, const QString &type,
                       const QString &paramsJson, QString *error);
    // 设备回执：ok=true → acked，false → failed；同时写 acked_at 与 result
    bool applyCommandAck(const QString &cmdId, bool ok, const QString &result, QString *error);
    // 超时：只把仍是 sent 的指令标成 timeout（已 acked/failed 的不动）
    bool applyCommandTimeout(const QString &cmdId, const QString &result, QString *error);
    // 查一条指令当前状态（超时检查用）；found=false 表示 cmdId 不存在
    bool queryCommandStatus(const QString &cmdId, QString &status, bool &found, QString *error);
    // 单条指令完整 JSON（GET /api/cmd?id=）
    bool queryCommand(const QString &cmdId, QJsonObject &row, bool &found, QString *error);
    // 某设备的指令记录（按 issued_at 倒序，最多 limit 条）
    bool queryCommands(const QString &deviceId, int limit, QJsonArray &rows, QString *error);

private:
    bool ensureOpen(QString *error);
    bool openWithMysql(QString *error);
    bool openWithOdbc(QString *error);
    bool verifySchema(QString *error);
    void resetConnection();
    void noteSqlError(const QSqlError &error);
    void processError(const QSqlError &error, QString *out);

    MysqlConfig m_config;
    QString m_connectionName = QStringLiteral("vital-cloud-main");
    QSqlDatabase m_db;
    bool m_needsReopen = false;   // 上次操作报了连接级错误，下次访问前要重建连接
};
