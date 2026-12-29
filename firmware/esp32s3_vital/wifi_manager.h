#pragma once

#include <Arduino.h>

// 模块 1：WiFi 接入与断线重连（对应端侧“网络传输”这一层）
//
// 用法：setup() 里调一次 begin()，之后每轮 loop() 都要调 loop()。
// 特性：
//   - 上电自动连接 vital_config.h 里的 WIFI_SSID / WIFI_PASSWORD
//   - 底层开启自动重连；另外每 10 秒“连不上/掉线后”主动重新发起一次连接（双保险）
//   - 连上/掉线都会打串口日志（带 IP、信号强度），便于答辩演示时看状态
namespace WifiManager {

void begin();            // 初始化并开始连接（非阻塞）
void loop();             // 每轮主循环调用：检测状态、超时重连
bool isConnected();      // 当前是否已连上 WiFi
int  rssi();             // 信号强度 dBm（未连接返回 0）
String ip();             // 当前 IP 字符串（未连接返回 "0.0.0.0"）

}  // namespace WifiManager
