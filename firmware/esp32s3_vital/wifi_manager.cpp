#include "wifi_manager.h"

#include <WiFi.h>

#include "vital_config.h"

namespace {

const unsigned long RETRY_INTERVAL_MS = 10000;  // 未连上时，每 10 秒主动重连一次

bool s_wasConnected = false;            // 上一轮是不是“已连接”，用来只在状态变化时打日志
unsigned long s_lastAttemptMs = 0;      // 上一次发起连接/重连的时间

// WiFi.status() 的数字状态翻译成人话，方便串口里直接看出卡在哪
const char* statusName(wl_status_t st) {
  switch (st) {
    case WL_IDLE_STATUS:     return "空闲";
    case WL_NO_SSID_AVAIL:   return "搜不到这个 WiFi（名字/大小写不对，或热点是 5G）";
    case WL_SCAN_COMPLETED:  return "扫描完成";
    case WL_CONNECTED:       return "已连接";
    case WL_CONNECT_FAILED:  return "连接失败（密码不对？）";
    case WL_CONNECTION_LOST: return "连接丢失";
    case WL_DISCONNECTED:    return "未连接";
    default:                 return "未知状态";
  }
}

}  // namespace

namespace WifiManager {

void begin() {
  WiFi.persistent(false);     // 不要把每次连接参数写进 flash，省得反复擦写
  WiFi.mode(WIFI_STA);        // 只做站点（连路由器），不做热点
  WiFi.setHostname(DEVICE_ID);
  WiFi.setAutoReconnect(true);  // 底层自动重连（第一次连上之后才起作用）
  WiFi.setSleep(false);         // 关闭 modem sleep：响应快、不容易被路由器踢掉；代价是功耗略高（接电源演示够用）
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  s_wasConnected = false;
  s_lastAttemptMs = millis();
  Serial.printf("[WiFi] 正在连接 SSID=\"%s\" ...\n", WIFI_SSID);
}

void loop() {
  unsigned long now = millis();

  if (WiFi.status() == WL_CONNECTED) {
    if (!s_wasConnected) {
      s_wasConnected = true;
      Serial.printf("[WiFi] 已连接  IP=%s  RSSI=%d dBm  信道=%d\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
    }
    return;
  }

  // 刚掉线：打一条日志，从这一刻开始算重连计时
  if (s_wasConnected) {
    s_wasConnected = false;
    s_lastAttemptMs = now;
    Serial.printf("[WiFi] 连接断开（%s），等待自动重连...\n", statusName(WiFi.status()));
  }

  // 超时仍未连上：主动重新发起一次（有些路由器/手机热点不会让底层自动重连成功）
  if (now - s_lastAttemptMs >= RETRY_INTERVAL_MS) {
    s_lastAttemptMs = now;
    Serial.printf("[WiFi] 重连尝试（当前状态：%s）...\n", statusName(WiFi.status()));
    WiFi.disconnect();  // 清掉半连接状态，再重新 begin
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

bool isConnected() {
  return WiFi.status() == WL_CONNECTED;
}

int rssi() {
  return isConnected() ? WiFi.RSSI() : 0;
}

String ip() {
  return isConnected() ? WiFi.localIP().toString() : String("0.0.0.0");
}

}  // namespace WifiManager
