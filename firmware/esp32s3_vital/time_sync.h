#pragma once

#include <Arduino.h>

// 模块 2：SNTP 对时（时间戳对齐）
//
// 协议要求报文里的 ts 是设备时间（Unix 秒）。ESP32-S3 上电后内部时钟从 1970 开始，
// 不对时直接发会被云端以“ts 超前/不合理”拒收，所以必须先用 SNTP 拿到真实时间。
namespace TimeSync {

void begin();                               // 配置 SNTP 服务器（UTC，不做时区换算）
bool isSynced();                            // 时间是否已经是真实时间（不是 1970）
bool ensureSynced(uint32_t timeoutMs);      // 阻塞等待对时，最多等 timeoutMs 毫秒；成功返回 true
uint32_t nowEpoch();                        // 当前 Unix 秒（只在 isSynced() 为 true 后使用）

}  // namespace TimeSync
