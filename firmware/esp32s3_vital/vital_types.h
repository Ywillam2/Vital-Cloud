#pragma once

#include <Arduino.h>

// 一次采样的生理参数，与 docs/protocol.md 第 2 节一一对应。
// hasXxx = false 的字段不会出现在 JSON 里（协议要求“没有的字段直接不要写”，不能写 0 占位）。
struct VitalSample {
  bool  hasHr;
  int   hr;            // 心率 bpm，合理范围 20 ~ 250
  bool  hasSpo2;
  int   spo2;          // 血氧饱和度 %，合理范围 50 ~ 100
  bool  hasResp;
  int   resp;          // 呼吸率 次/分，合理范围 4 ~ 60
  bool  hasTemp;
  float temp;          // 体温 ℃，合理范围 30.0 ~ 43.0（上报保留一位小数）
  char  activity[17];  // 活动状态 still / walk / rest，空串表示没有，最多 16 字符
  bool  hasBattery;
  int   battery;       // 电量 %，0 ~ 100
};
