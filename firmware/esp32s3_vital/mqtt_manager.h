#pragma once

#include <Arduino.h>

// 模块 6：MQTT 上报与设备状态（对应 docs/protocol.md）
//
// 约定（与云端后端一致）：
//   - 上行遥测：主题 vital/<deviceId>/up，载荷为 JSON，QoS 1，不 retain
//   - 上线状态：主题 vital/<deviceId>/status，载荷 online，QoS 1，retain
//   - 遗嘱 LWT：设备异常掉线时由 Broker 代发 vital/<deviceId>/status -> offline（QoS 1，retain）
//   - 下行指令：订阅 cmd/<deviceId>/req（v0.91），执行后回 cmd/<deviceId>/ack
//   - 硬件状态：vital/<deviceId>/quality（v0.91），QoS 1，retain
//   - clientId = deviceId
//
// MQTT 库：ArduinoMqttClient 0.1.8（源码已内置在工程 src/ 目录，不需要在库管理器里安装）
// 选它而不是更常见的 PubSubClient，是因为 PubSubClient 的 publish 只支持 QoS 0，
// 拿不到 Broker 的 PUBACK 确认，做不了“确认送达后才从缓存里删掉”。
namespace MqttManager {

// 下行命令回调：topic 如 cmd/device001/interval，payload 为消息内容（已补 '\0'）
typedef void (*CommandHandler)(const char* topic, const char* payload, int len);

void begin(CommandHandler onCommand);   // 记下主题/遗嘱/回调（不联网）
void loop();                            // 每轮主循环调用：收下行消息 + 断线 5 秒重连
bool isConnected();                     // MQTT 是否在线

// 发布一条遥测（QoS 1）。拿到 Broker 的 PUBACK 返回 true；未连接或没等到确认返回 false
bool publishTelemetry(const char* payload);

// 发布设备状态 online / offline（QoS 1，retain=true）
bool publishStatus(const char* status);

// v0.91：发布指令回执 cmd/<deviceId>/ack（QoS 1，不 retain）
bool publishAck(const char* payload);

// v0.91：发布设备硬件状态 vital/<deviceId>/quality（QoS 1，retain=true）
bool publishQuality(const char* payload);

const char* topicUp();                  // "vital/<deviceId>/up"
const char* topicStatus();              // "vital/<deviceId>/status"
const char* topicAck();                 // "cmd/<deviceId>/ack"
const char* topicQuality();             // "vital/<deviceId>/quality"

}  // namespace MqttManager
