/*
 * esp32s3_vital —— 面向慢性病患者的便携式多生理参数监测仪 · ESP32-S3 端侧固件
 * 毕业设计《便携式多生理参数监测仪与云端预警平台》端侧部分
 *
 * 做什么（对应 docs/protocol.md 第 6 节“给设备端固件的对接要点”）：
 *   1. 连 WiFi，断线自动重连                     -> wifi_manager.h/.cpp
 *   2. SNTP 对时，拿到真实 Unix 秒再填 ts         -> time_sync.h/.cpp
 *   3. 采样（目前是模拟数据源，接传感器后只换它）  -> sensor_sim.h/.cpp
 *   4. 本地清洗（剔除明显不可能的指标）+ 组 JSON   -> vital_payload.h/.cpp
 *   5. 断网缓存：发不出去就暂存，重连后原样补发     -> offline_buffer.h/.cpp
 *   6. MQTT 上报：vital/<id>/up（QoS1 不 retain）、
 *      上线状态 vital/<id>/status（QoS1 retain）、
 *      遗嘱 offline、订阅下行 cmd/<id>/#          -> mqtt_manager.h/.cpp
 *
 * 用法：打开本目录下的 esp32s3_vital.ino，先把 vital_config.h 里的
 *       WIFI_SSID / WIFI_PASSWORD / MQTT_HOST 改成真实值，再上传。
 *
 * 依赖库：ArduinoMqttClient 0.1.8 —— 源码已放在本目录 src/ 下（免安装，离线可编译）
 * 开发板：Arduino IDE 安装 “esp32” by Espressif Systems 后选 “ESP32S3 Dev Module”
 */

#include <esp_system.h>

#include "vital_config.h"
#include "vital_types.h"
#include "wifi_manager.h"
#include "time_sync.h"
#include "mqtt_manager.h"
#include "vital_payload.h"
#include "offline_buffer.h"
#include "sensor_sim.h"

// ---------------- 全局状态 ----------------

// 断网缓存：容量 × 单条长度 ≈ 11.5 KB，必须放全局区（不能放在函数栈上）
static OfflineBuffer g_offline;

static uint32_t g_intervalSec = PUBLISH_INTERVAL_SEC;  // 当前上报间隔（可被下行命令临时修改）
static unsigned long g_lastSampleMs = 0;               // 上一次采样的时刻
static unsigned long g_lastHeartbeatMs = 0;            // 上一次打印心跳的时刻
static uint32_t g_sampleSeq = 0;                       // 本次通电第几次采样
static uint32_t g_publishedCount = 0;                  // 本次通电累计被 broker 确认的条数

// ---------------- 启动信息 ----------------

// 复位原因翻译成人话（ESP32 的 esp_reset_reason()），演示时能看出板子是上电还是崩了
static const char* resetReasonName() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "上电";
    case ESP_RST_EXT:       return "外部复位（按了 RST 键）";
    case ESP_RST_SW:        return "软件复位";
    case ESP_RST_PANIC:     return "异常崩溃复位";
    case ESP_RST_INT_WDT:   return "中断看门狗复位";
    case ESP_RST_TASK_WDT:  return "任务看门狗复位";
    case ESP_RST_WDT:       return "看门狗复位";
    case ESP_RST_DEEPSLEEP: return "深度睡眠唤醒";
    case ESP_RST_BROWNOUT:  return "欠压复位（供电不足）";
    default:                return "其他/未知";
  }
}

static void printBanner() {
  Serial.println();
  Serial.println("============================================================");
  Serial.println("  便携式多生理参数监测仪 · ESP32-S3 端侧固件");
  Serial.println("  WiFi -> SNTP 对时 -> MQTT 上报 -> 断网缓存补发");
  Serial.println("============================================================");
  Serial.printf("芯片：%s rev%d   设备号：%s\n", ESP.getChipModel(), ESP.getChipRevision(), DEVICE_ID);
  Serial.printf("复位原因：%s   可用堆：%u 字节\n", resetReasonName(), (unsigned)ESP.getFreeHeap());
}

// vital_config.h 里的占位符还没改掉的话，不联网，停在串口提示上
static bool configIsPlaceholder() {
  return strcmp(WIFI_SSID, "YOUR_WIFI_SSID") == 0 ||
         strcmp(WIFI_PASSWORD, "YOUR_WIFI_PASSWORD") == 0 ||
         strcmp(MQTT_HOST, "YOUR_BROKER_IP") == 0;
}

// ---------------- 下行命令（cmd/<deviceId>/#）----------------

// 目前只认一种：{"interval": 30} —— 临时改上报间隔（秒），仅本次通电有效
static void handleCommand(const char* topic, const char* payload, int len) {
  (void)topic;
  (void)len;

  const char* key = strstr(payload, "\"interval\"");
  if (key == nullptr) {
    Serial.println("[下行] 未识别的命令（目前只支持 {\"interval\":秒}），忽略");
    return;
  }
  const char* colon = strchr(key, ':');
  if (colon == nullptr) {
    return;
  }

  long v = strtol(colon + 1, nullptr, 10);
  if (v >= 1 && v <= 3600) {
    g_intervalSec = (uint32_t)v;
    Serial.printf("[下行] 上报间隔已改为 %lu 秒（仅本次通电有效，重新上电回到 %d 秒）\n",
                  (unsigned long)g_intervalSec, PUBLISH_INTERVAL_SEC);
  } else {
    Serial.println("[下行] interval 超出 [1, 3600] 秒，忽略");
  }
}

// ---------------- 断网缓存补发 ----------------

// 连上 Broker 后，把缓存里最旧的报文按顺序补发；QoS1 拿到 PUBACK 才从缓存里删
static void drainOffline() {
  if (!MqttManager::isConnected() || g_offline.count() == 0) {
    return;
  }

  int sent = 0;
  // 一轮主循环最多补发 5 条，避免积压很多时长时间卡在发布里
  while (g_offline.count() > 0 && sent < 5) {
    const char* payload = g_offline.peek();
    if (!MqttManager::publishTelemetry(payload)) {
      break;  // 没拿到 PUBACK：留在缓存里，下一轮再试
    }
    g_offline.pop();
    g_publishedCount++;
    sent++;
  }

  if (sent > 0) {
    Serial.printf("[补发] 本轮补发 %d 条（原时间戳不变），缓存剩余 %d 条，累计发布 %lu 条\n",
                  sent, g_offline.count(), (unsigned long)g_publishedCount);
  }
}

// ---------------- 一次采样 -> 清洗 -> 组包 -> 上报 / 缓存 ----------------

static void takeSampleAndPublish() {
  // 1) 读一次（模拟数据源；接传感器后改 sensor_sim.cpp，这里不用动）
  VitalSample s = SensorSim::read();

  // 2) 本地清洗：明显不可能的指标剔除，四个全没了就不上报
  if (!sanitizeSample(s)) {
    Serial.println("[采样] 四个生理指标全部超出合理范围，本次不上报");
    return;
  }

  // 3) 组 JSON（格式见 docs/protocol.md 第 2 节）
  uint32_t ts = TimeSync::nowEpoch();
  uint16_t msPart = (uint16_t)(millis() % 1000UL);  // 只用于 msgId 里的毫秒部分，便于追溯
  char payload[OFFLINE_PAYLOAD_MAX];
  int len = buildVitalPayload(s, ts, msPart, payload, sizeof(payload));
  if (len <= 0) {
    Serial.println("[上报] 报文组装失败（缓冲区不够），本次丢弃");
    return;
  }

  g_sampleSeq++;
  Serial.printf("[采样] #%lu ts=%lu %d 字节  %s\n", (unsigned long)g_sampleSeq, (unsigned long)ts, len, payload);

  // 4) 在线、且前面没有积压 -> 直发；否则先入缓存，由 drainOffline() 按顺序补发
  if (MqttManager::isConnected() && g_offline.count() == 0 && MqttManager::publishTelemetry(payload)) {
    g_publishedCount++;
    Serial.printf("[上报] 已发布到 %s（QoS 1 已确认）\n", MqttManager::topicUp());
    return;
  }

  uint32_t droppedBefore = g_offline.droppedCount();
  if (!g_offline.push(payload)) {
    Serial.println("[缓存] 入缓存失败（报文过长），本次丢弃");
    return;
  }
  if (g_offline.droppedCount() != droppedBefore) {
    Serial.printf("[缓存] 缓存已满，丢掉最旧的一条（累计丢弃 %lu 条）\n", (unsigned long)g_offline.droppedCount());
  }
  Serial.printf("[缓存] 当前离线或发布未确认，已暂存（%d/%d 条），连上后按原时间戳补发\n",
                g_offline.count(), g_offline.capacity());
}

// ---------------- 状态心跳（每 60 秒一行，演示时看设备状态用）----------------

static void printHeartbeat(unsigned long now) {
  if (now - g_lastHeartbeatMs < 60000UL) {
    return;
  }
  g_lastHeartbeatMs = now;
  Serial.printf("[心跳] 运行 %lu 秒  堆=%u  WiFi RSSI=%d dBm  MQTT=%s  缓存=%d/%d  已发布=%lu  已丢=%lu\n",
                now / 1000UL, (unsigned)ESP.getFreeHeap(), WifiManager::rssi(),
                MqttManager::isConnected() ? "在线" : "离线",
                g_offline.count(), g_offline.capacity(),
                (unsigned long)g_publishedCount, (unsigned long)g_offline.droppedCount());
}

// ---------------- Arduino 入口 ----------------

void setup() {
  Serial.begin(115200);
  delay(300);  // 等串口稳定，第一行日志才不会丢
  printBanner();

  if (configIsPlaceholder()) {
    Serial.println("[配置] vital_config.h 里还是占位符：请先把 WIFI_SSID / WIFI_PASSWORD / MQTT_HOST 改成真实值");
    Serial.println("[配置] 改完保存并重新上传。现在停在 setup 里，不会联网。");
    while (true) {
      delay(1000);
    }
  }

  g_offline.begin();
  SensorSim::begin();              // 数据源
  MqttManager::begin(handleCommand);// 主题、clientId、遗嘱、下行回调（还没联网）
  WifiManager::begin();            // 开始连 WiFi（非阻塞）
  TimeSync::begin();               // 配置 SNTP（拿到 WiFi 后才会真正对时）

  Serial.printf("[配置] 设备号=%s  上报间隔=%lu 秒  Broker=%s:%d  缓存容量=%d 条\n",
                DEVICE_ID, (unsigned long)g_intervalSec, MQTT_HOST, MQTT_PORT, g_offline.capacity());
}

void loop() {
  // 1) WiFi 状态机：没连上就等它重连，连上之前不采样、不上报
  WifiManager::loop();
  if (!WifiManager::isConnected()) {
    delay(20);
    return;
  }

  // 2) 时间没对上先不发（1970 年的 ts 会被云端拒收）；每轮最多等 10 秒，等不到下一轮再试
  if (!TimeSync::isSynced()) {
    TimeSync::ensureSynced(10000);
    return;
  }

  // 3) MQTT 状态机：收下行消息、心跳、断线 5 秒重连（连上后自动发 online）
  MqttManager::loop();

  // 4) 把断网期间攒下的旧报文按顺序补发
  drainOffline();

  // 5) 到点采样上报
  unsigned long now = millis();
  if (now - g_lastSampleMs >= g_intervalSec * 1000UL) {
    g_lastSampleMs = now;
    takeSampleAndPublish();
  }

  printHeartbeat(now);
  delay(10);  // 让出 CPU、喂看门狗，也顺便让 WiFi 协议栈有时间处理收包
}
