#include "time_sync.h"

#include <time.h>

#include "vital_config.h"

namespace {

// 2023-11-14 08:13:20 UTC 的 Unix 秒。比它小说明 SNTP 还没拿到时间（板子上电默认从 1970 开始）。
// 只用来判断“时间是不是真的”，不是业务阈值。
const uint32_t MIN_VALID_EPOCH = 1700000000UL;

bool s_sntpConfigured = false;

}  // namespace

namespace TimeSync {

void begin() {
  // 两个 0：gmtOffset=0、daylightOffset=0 → 拿到的就是 UTC 的 Unix 秒，不做时区换算。
  // 协议里 ts 存的就是 Unix 秒（和数据库里 BIGINT 的 ts 一致），时区只在看板显示时才考虑。
  configTime(0, 0, NTP_SERVER1, NTP_SERVER2, NTP_SERVER3);
  s_sntpConfigured = true;
  Serial.printf("[对时] 已配置 SNTP：%s / %s / %s\n", NTP_SERVER1, NTP_SERVER2, NTP_SERVER3);
}

bool isSynced() {
  return (uint32_t)time(nullptr) >= MIN_VALID_EPOCH;
}

bool ensureSynced(uint32_t timeoutMs) {
  if (isSynced()) {
    return true;
  }
  if (!s_sntpConfigured) {
    begin();
  }

  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    if (isSynced()) {
      Serial.printf("[对时] 成功：Unix 秒 = %lu\n", (unsigned long)time(nullptr));
      return true;
    }
    delay(250);
  }

  Serial.println("[对时] 超时：还没拿到时间（检查网络是否放行 UDP 123，或在 vital_config.h 里换 NTP 服务器）");
  return false;
}

uint32_t nowEpoch() {
  return (uint32_t)time(nullptr);
}

}  // namespace TimeSync
