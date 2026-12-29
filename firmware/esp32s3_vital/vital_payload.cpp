#include "vital_payload.h"

#include <math.h>
#include <stdarg.h>
#include <string.h>

#include "vital_config.h"

namespace {

// 往 out[pos] 后面追加一段格式化文本；放不下就把 pos 置 -1 表示失败
bool appendf(char* out, size_t outSize, int& pos, const char* fmt, ...) {
  if (pos < 0 || (size_t)pos >= outSize) {
    pos = -1;
    return false;
  }
  va_list ap;
  va_start(ap, fmt);
  int w = vsnprintf(out + pos, outSize - (size_t)pos, fmt, ap);
  va_end(ap);
  if (w < 0 || (size_t)w >= outSize - (size_t)pos) {
    pos = -1;
    return false;
  }
  pos += w;
  return true;
}

}  // namespace

bool sanitizeSample(VitalSample& s) {
  // 范围与 docs/protocol.md 第 2 节完全一致（这里的范围很宽，只是挡住明显不可能的值；
  // 真正“正不正常”的个体化判断在云端做）
  if (s.hasHr && (s.hr < 20 || s.hr > 250)) {
    Serial.printf("[清洗] hr=%d 超出合理范围 [20, 250]，剔除\n", s.hr);
    s.hasHr = false;
  }
  if (s.hasSpo2 && (s.spo2 < 50 || s.spo2 > 100)) {
    Serial.printf("[清洗] spo2=%d 超出合理范围 [50, 100]，剔除\n", s.spo2);
    s.hasSpo2 = false;
  }
  if (s.hasResp && (s.resp < 4 || s.resp > 60)) {
    Serial.printf("[清洗] resp=%d 超出合理范围 [4, 60]，剔除\n", s.resp);
    s.hasResp = false;
  }
  // 写成“取反”的形式：顺带把 NaN 也挡掉（NaN 与任何数比较都为假）
  if (s.hasTemp && !(s.temp >= 30.0f && s.temp <= 43.0f)) {
    Serial.printf("[清洗] temp=%.1f 超出合理范围 [30.0, 43.0]，剔除\n", s.temp);
    s.hasTemp = false;
  }
  if (s.hasBattery && (s.battery < 0 || s.battery > 100)) {
    s.hasBattery = false;  // 电量不合法只是不带这个字段，不影响上报
  }
  if (strlen(s.activity) > 16) {
    s.activity[0] = '\0';  // 协议要求 activity 最多 16 字符
  }

  return s.hasHr || s.hasSpo2 || s.hasResp || s.hasTemp;
}

int buildVitalPayload(const VitalSample& s, uint32_t ts, uint16_t msPart, char* out, size_t outSize) {
  if (out == nullptr || outSize == 0) {
    return -1;
  }

  int pos = 0;
  // 开头的固定字段：msgId（deviceId-时间戳毫秒）和 ts（Unix 秒）
  if (!appendf(out, outSize, pos, "{\"msgId\":\"%s-%lu%03u\",\"ts\":%lu",
               DEVICE_ID, (unsigned long)ts, (unsigned)msPart, (unsigned long)ts)) {
    return -1;
  }

  // 可选字段：没有就不写（协议：没有的字段直接不要写，不要写 0 占位）
  if (s.hasHr && !appendf(out, outSize, pos, ",\"hr\":%d", s.hr)) return -1;
  if (s.hasSpo2 && !appendf(out, outSize, pos, ",\"spo2\":%d", s.spo2)) return -1;
  if (s.hasResp && !appendf(out, outSize, pos, ",\"resp\":%d", s.resp)) return -1;
  if (s.hasTemp) {
    // 不直接用 %f 打印浮点（有些平台的 printf 默认不支持浮点），改成按“十分之一度”的整数拼
    int t10 = (int)lroundf(s.temp * 10.0f);
    if (!appendf(out, outSize, pos, ",\"temp\":%d.%d", t10 / 10, t10 % 10)) return -1;
  }
  if (s.activity[0] != '\0' && !appendf(out, outSize, pos, ",\"activity\":\"%s\"", s.activity)) return -1;
  if (s.hasBattery && !appendf(out, outSize, pos, ",\"battery\":%d", s.battery)) return -1;

  if (!appendf(out, outSize, pos, "}")) return -1;
  return pos;
}
