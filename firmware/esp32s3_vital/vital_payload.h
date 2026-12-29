#pragma once

#include <Arduino.h>

#include "vital_types.h"

// 模块 4：本地清洗 + 上行报文组装
//
// 清洗：把明显不可能的指标剔除（传感器脱落、伪迹），与 docs/protocol.md 第 2 节的合理范围一致。
//       云端也会做同样的范围校验并留底（vital_reject），端侧先做一遍是为了不把废数据发上网、
//       也不让废数据占用断网缓存。
// 组装：按 docs/protocol.md 第 2 节的格式拼成 UTF-8 JSON，一条约 120 字节（要求 ≤256 字节）。

bool sanitizeSample(VitalSample& s);
// 返回 true 表示四个生理指标（hr/spo2/resp/temp）里至少还剩一个可以上报。
// 被剔除的指标 hasXxx 置 false（报文里就不会出现该字段，不会写 0 占位）。

int buildVitalPayload(const VitalSample& s, uint32_t ts, uint16_t msPart, char* out, size_t outSize);
// ts：Unix 秒；msPart：0~999，只用来拼 msgId（如 device001-1766581812345），方便追溯。
// 返回写入的字符数；缓冲区不够则返回 -1。
