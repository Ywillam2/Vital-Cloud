#pragma once

#include <Arduino.h>

#include "vital_types.h"

// 模块 3：数据采集 —— 目前是“模拟数据源”
//
// 板子到手、传感器还没接的时候，用它产生一位“稳定期 COPD 患者”的合理数据，
// 让“WiFi → SNTP → MQTT → 云端入库”整条链路先跑通（和 vital-sim 的 normal 场景一个思路）。
//
// 以后接真实传感器（MAX30102 心率血氧、体温传感器、MPU6050 活动状态等）时：
//   保持 SensorSim::begin() / read() 两个函数名和 VitalSample 结构不变，只换这里的实现，
//   没有的指标把对应的 hasXxx 置 false 即可（报文里就不会出现该字段），主程序一行不用改。
namespace SensorSim {

void begin();          // 初始化（随机种子、个体差异）
VitalSample read();    // 读一次，返回这一次的生理参数

// v0.91 手指按压检测：当前有没有手指按在传感器上。
// 现在是模拟数据源，默认一直“有按压”（返回 true）；接真传感器后在 .cpp 里按实际信号改：
//   例如 MAX30102 看红外反射强度是否高于阈值；体温传感器看读数是否接近体温（不是室温）。
bool fingerPresent();

}  // namespace SensorSim
