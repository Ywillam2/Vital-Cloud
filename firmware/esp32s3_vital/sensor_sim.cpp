#include "sensor_sim.h"

#include <math.h>
#include <string.h>

namespace {

// 一个虚拟患者的“居家基线”（安静状态）：心率 ~74、血氧 ~96.5、呼吸 ~15、体温 ~36.5
float s_hr = 74.0f;
float s_spo2 = 96.5f;
float s_resp = 15.0f;
float s_temp = 36.5f;
int s_battery = 100;
uint32_t s_seq = 0;

float clampf(float v, float lo, float hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

}  // namespace

namespace SensorSim {

void begin() {
  // 用芯片唯一地址 + 上电时间做随机种子：不同板子、不同次上电的序列都不一样
  randomSeed((uint32_t)((uint32_t)ESP.getEfuseMac() ^ (uint32_t)millis()));

  // 让不同设备有一点个体差异（±2 bpm），多块板子同时演示时数据不会一模一样
  s_hr += (float)((uint32_t)(ESP.getEfuseMac() & 0xFF) % 5) - 2.0f;

  s_seq = 0;
  s_battery = 100;
  Serial.println("[采集] 当前为模拟数据源（未接真实传感器）；接传感器后只改 sensor_sim.cpp 即可");
}

VitalSample read() {
  s_seq++;

  // 随机游走：每次只在上一次基础上动一点，模拟真实生理信号的缓慢波动（不会上蹿下跳）
  s_hr   = clampf(s_hr   + (float)random(-15, 16) / 10.0f, 58.0f, 102.0f);
  s_spo2 = clampf(s_spo2 + (float)random(-3, 4)   / 10.0f, 93.0f, 99.0f);
  s_resp = clampf(s_resp + (float)random(-3, 4)   / 10.0f, 10.0f, 22.0f);
  s_temp = clampf(s_temp + (float)random(-1, 2)   / 10.0f, 36.1f, 37.0f);

  VitalSample s = {};
  s.hasHr = true;
  s.hr = (int)lroundf(s_hr);
  s.hasSpo2 = true;
  s.spo2 = (int)lroundf(s_spo2);
  s.hasResp = true;
  s.resp = (int)lroundf(s_resp);
  s.hasTemp = true;
  s.temp = s_temp;

  // 大部分时间居家静坐/卧床（still），偶尔走动（walk）
  strcpy(s.activity, (s_seq % 7 == 0) ? "walk" : "still");

  s.hasBattery = true;
  s.battery = s_battery;
  if (s_seq % 30 == 0 && s_battery > 1) {
    s_battery--;  // 每 30 次采样掉 1% 电量，仅用于演示
  }

  return s;
}

bool fingerPresent() {
  // 模拟数据源：默认一直有手指按着（接真传感器后按实际信号改，见 sensor_sim.h 注释）
  return true;
}

}  // namespace SensorSim
