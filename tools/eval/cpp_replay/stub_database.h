#pragma once

// C++ 回放 harness 的 stub 数据库层：
// 不需要 MySQL —— insertAlert() 只是把事件收集到 g_recordedAlerts 里，供 main.cpp 落盘。
// 其余被 AlertEngine / BaselineService 引用到的方法返回空/false（harness 不走 refreshNow）。

#include <vector>

#include "alertevent.h"

extern std::vector<AlertEvent> g_recordedAlerts;
