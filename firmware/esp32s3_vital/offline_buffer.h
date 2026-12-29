#pragma once

#include <Arduino.h>

#include "vital_config.h"

// 模块 5：断网缓存（环形缓冲）
//
// 用途：WiFi/MQTT 断开或发布失败时，把已经组好的 JSON 原文（含原 ts）按顺序暂存；
//       重连后从最旧的一条开始原样补发。云端靠 (device_id, ts) 唯一键自动去重，
//       所以即使“以为没发出去、其实发出去了”再补发一次，也不会重复入库（至少一次投递）。
//
// 空间：OFFLINE_BUFFER_CAPACITY 条 × OFFLINE_PAYLOAD_MAX 字节，默认 60×192 ≈ 11.5 KB。
//       实例必须放在全局区（static），不要放函数栈上。
// 说明：内容存在 RAM 里，断电会清空；断网但设备不掉电的情况都能救回来。
class OfflineBuffer {
 public:
  OfflineBuffer();

  void begin();                        // 清空
  bool push(const char* payload);      // 入队一条；满了丢最旧的（droppedCount()+1）；太长放不下返回 false
  const char* peek() const;            // 看最旧的一条（空则返回 nullptr）
  void pop();                          // 删掉最旧的一条（确认发出去之后调）
  int count() const;                   // 当前缓存条数
  int capacity() const;                // 容量
  uint32_t droppedCount() const;       // 因为满而丢掉的总条数

 private:
  char _slots[OFFLINE_BUFFER_CAPACITY][OFFLINE_PAYLOAD_MAX];  // 环形数组：每条存一整段 JSON 原文
  int _head;      // 最旧一条的下标
  int _count;     // 当前条数
  uint32_t _dropped;
};
