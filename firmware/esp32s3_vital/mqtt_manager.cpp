#include "mqtt_manager.h"

// MQTT 库 ArduinoMqttClient 0.1.8 的源码已经直接放在本工程 src/ 目录里，
// 不用在 Arduino IDE 的库管理器里安装（离线也能编译）。
#include "src/ArduinoMqttClient.h"
#include <WiFi.h>

#include "vital_config.h"
#include "wifi_manager.h"

namespace {

WiFiClient s_wifiClient;          // 底层 TCP 连接（ESP32 WiFi 的普通客户端）
MqttClient s_mqtt(s_wifiClient);  // MQTT 协议封装

MqttManager::CommandHandler s_cmdHandler = nullptr;

char s_topicUp[64];      // vital/<deviceId>/up
char s_topicStatus[64];  // vital/<deviceId>/status
char s_topicCmd[64];     // cmd/<deviceId>/req
char s_topicAck[64];     // cmd/<deviceId>/ack
char s_topicQuality[64]; // vital/<deviceId>/quality

bool s_wasConnected = false;          // 上一轮是否在线（用来只在状态变化时打日志）
bool s_everTried = false;             // 是否已经尝试过第一次连接
unsigned long s_lastAttemptMs = 0;    // 上一次连接尝试的时间
const unsigned long RECONNECT_INTERVAL_MS = 5000;  // 连不上/掉线后每 5 秒重连一次

// 连接错误码翻译成人话（错误码定义见 ArduinoMqttClient 的 MqttClient.h）
const char* errorText(int code) {
  switch (code) {
    case MQTT_CONNECTION_REFUSED:
      return "网络层连不上：Broker 地址/端口不对、Mosquitto 没启动，或被防火墙拦住";
    case MQTT_CONNECTION_TIMEOUT:
      return "等待 Broker 回应超时";
    case MQTT_UNACCEPTABLE_PROTOCOL_VERSION:
      return "协议版本不被接受";
    case MQTT_IDENTIFIER_REJECTED:
      return "clientId 被 Broker 拒绝";
    case MQTT_SERVER_UNAVAILABLE:
      return "Broker 服务暂不可用";
    case MQTT_BAD_USER_NAME_OR_PASSWORD:
      return "用户名或密码错误（检查 MQTT_USER / MQTT_PASS）";
    case MQTT_NOT_AUTHORIZED:
      return "未授权";
    default:
      return "未知错误";
  }
}

// 下行消息回调：库里只告诉我们“来了多少字节”，主题和内容要自己读出来。
// 读完整个载荷库才会自动回 PUBACK（QoS 1），所以这里必须把 available() 读干净。
void onMqttMessage(int messageSize) {
  (void)messageSize;

  String topic = s_mqtt.messageTopic();
  char buf[192];
  int n = 0;
  while (s_mqtt.available() > 0) {
    int c = s_mqtt.read();
    if (c < 0) break;
    if (n < (int)sizeof(buf) - 1) buf[n++] = (char)c;  // 超长部分丢弃，但仍要读干净
  }
  buf[n] = '\0';

  Serial.printf("[MQTT] 收到下行消息：主题=%s 载荷=%s\n", topic.c_str(), buf);
  if (s_cmdHandler != nullptr) {
    s_cmdHandler(topic.c_str(), buf, n);
  }
}

// 尝试连接一次 Broker。成功后会补发上线状态、订阅下行主题
bool connectNow() {
  Serial.printf("[MQTT] 正在连接 Broker %s:%d ...\n", MQTT_HOST, MQTT_PORT);

  if (!s_mqtt.connect(MQTT_HOST, MQTT_PORT)) {
    int err = s_mqtt.connectError();
    Serial.printf("[MQTT] 连接失败（错误码 %d：%s），5 秒后重试\n", err, errorText(err));
    return false;
  }

  Serial.printf("[MQTT] 已连接到 Broker（clientId=%s）\n", DEVICE_ID);

  // 1) 上线状态：vital/<id>/status -> online（QoS 1，retain）
  bool ok = MqttManager::publishStatus("online");
  Serial.printf("[MQTT] 上线状态 %s -> online（%s）\n", s_topicStatus, ok ? "QoS1 已确认" : "发布失败");

  // 2) 订阅下行指令主题 cmd/<id>/req（v0.91；只订阅 /req，别用 cmd/<id>/#——否则自己发的 ack 也会收到）
  if (s_mqtt.subscribe(s_topicCmd, 1)) {
    Serial.printf("[MQTT] 已订阅下行主题 %s（QoS 1）\n", s_topicCmd);
  } else {
    Serial.printf("[MQTT] 订阅 %s 失败（检查 ACL 是否给了设备 read cmd/<id>/req 的权限）\n", s_topicCmd);
  }
  return true;
}

}  // namespace

namespace MqttManager {

void begin(CommandHandler onCommand) {
  s_cmdHandler = onCommand;

  snprintf(s_topicUp, sizeof(s_topicUp), "vital/%s/up", DEVICE_ID);
  snprintf(s_topicStatus, sizeof(s_topicStatus), "vital/%s/status", DEVICE_ID);
  snprintf(s_topicCmd, sizeof(s_topicCmd), "cmd/%s/req", DEVICE_ID);
  snprintf(s_topicAck, sizeof(s_topicAck), "cmd/%s/ack", DEVICE_ID);
  snprintf(s_topicQuality, sizeof(s_topicQuality), "vital/%s/quality", DEVICE_ID);

  s_mqtt.setId(DEVICE_ID);  // clientId 用设备号本身；不要和后端 vital-cloud-backend 冲突
  if (strlen(MQTT_USER) > 0) {
    s_mqtt.setUsernamePassword(MQTT_USER, MQTT_PASS);
  }
  s_mqtt.setKeepAliveInterval(MQTT_KEEPALIVE_SEC * 1000UL);
  s_mqtt.setConnectionTimeout(5000);          // 连接、等 PUBACK 最多等 5 秒，不卡死主循环
  s_mqtt.setTxPayloadSize(256);               // 发送缓冲 256 字节，装得下一条完整报文（协议要求 ≤256）
  s_mqtt.onMessage(onMqttMessage);

  // 遗嘱（LWT）：设备断电/断网/心跳超时时，由 Broker 代发 offline
  // 主题 vital/<id>/status，QoS 1，retain=true（与 docs/protocol.md 第 1 节一致）
  s_mqtt.beginWill(s_topicStatus, (unsigned short)strlen("offline"), true, 1);
  s_mqtt.print("offline");
  s_mqtt.endWill();

  Serial.printf("[MQTT] 已配置：上行=%s  状态=%s  clientId=%s\n", s_topicUp, s_topicStatus, DEVICE_ID);
}

void loop() {
  if (s_mqtt.connected()) {
    s_mqtt.poll();  // 处理收到的消息 + 维护心跳（MQTT 层活着我们自己维护，WiFi 层 WifiManager 管）
    return;
  }

  // 刚刚掉线：清掉本地状态，5 秒后再试
  if (s_wasConnected) {
    s_wasConnected = false;
    Serial.println("[MQTT] 与 Broker 的连接已断开（Broker 重启 / 网络中断 / 心跳超时），5 秒后重连...");
    s_mqtt.stop();
    s_lastAttemptMs = millis();
    return;
  }

  if (!WifiManager::isConnected()) {
    return;  // 没有 WiFi 就先不去连 MQTT，等 WiFi 恢复
  }

  unsigned long now = millis();
  if (!s_everTried || (now - s_lastAttemptMs >= RECONNECT_INTERVAL_MS)) {
    s_everTried = true;
    s_lastAttemptMs = now;
    if (connectNow()) {
      s_wasConnected = true;
    }
  }
}

bool isConnected() {
  return s_mqtt.connected();
}

bool publishTelemetry(const char* payload) {
  if (payload == nullptr || !s_mqtt.connected()) {
    return false;
  }
  // retain=false：遥测数据不保留，否则新订阅者会先收到一条过期数据
  // qos=1：endMessage() 会等 Broker 回 PUBACK，返回 1 才算真的送达
  if (!s_mqtt.beginMessage(s_topicUp, false, 1)) {
    return false;
  }
  s_mqtt.print(payload);
  return s_mqtt.endMessage() == 1;
}

bool publishStatus(const char* status) {
  if (status == nullptr || !s_mqtt.connected()) {
    return false;
  }
  // retain=true：状态要保留，后连上来的订阅者也能立刻知道设备当前是否在线
  if (!s_mqtt.beginMessage(s_topicStatus, true, 1)) {
    return false;
  }
  s_mqtt.print(status);
  return s_mqtt.endMessage() == 1;
}

const char* topicUp() {
  return s_topicUp;
}

const char* topicStatus() {
  return s_topicStatus;
}

bool publishAck(const char* payload) {
  if (payload == nullptr || !s_mqtt.connected()) {
    return false;
  }
  // 回执不是状态，不 retain：后连上来的订阅者不该收到旧回执
  if (!s_mqtt.beginMessage(s_topicAck, false, 1)) {
    return false;
  }
  s_mqtt.print(payload);
  return s_mqtt.endMessage() == 1;
}

bool publishQuality(const char* payload) {
  if (payload == nullptr || !s_mqtt.connected()) {
    return false;
  }
  // 硬件状态是“状态”不是“事件”，retain=true：后订阅的设备也能立刻知道现在是不是未佩戴
  if (!s_mqtt.beginMessage(s_topicQuality, true, 1)) {
    return false;
  }
  s_mqtt.print(payload);
  return s_mqtt.endMessage() == 1;
}

const char* topicAck() {
  return s_topicAck;
}

const char* topicQuality() {
  return s_topicQuality;
}

}  // namespace MqttManager
