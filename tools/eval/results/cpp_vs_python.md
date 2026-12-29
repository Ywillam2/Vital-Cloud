# C++ 引擎回放 vs Python 离线镜像

- 队列：24 名虚拟患者 × 21 天，1 分钟采样，种子 2026
- 判定配置：基准配置（RuleConfig 默认：kJoint 2.0 / gammaV 1.5 / gate 3-3）
- Python 变体：`R1+G+D+V+R`（`tools/eval/algorithms.py` 的离线镜像）
- C++ 回放：`tools/eval/cpp_replay/` —— 真实 `BaselineService::computeBaseline` / `computeVolatility` + `AlertEngine`（risk.enabled=true），数据库用 stub 收集事件

| 指标 | Python 离线镜像 | C++ 引擎回放 |
|---|---|---|
| 检出率（全部） | 100.0% | 100.0% |
| 检出率（轻度） | 100.0% | 100.0% |
| 检出率（中/重度） | 100.0% | 100.0% |
| 平均提前量（h） | +10.6 | +10.6 |
| 早于临床时刻占比 | 100% | 100% |
| 误报时段 / 人天 | 0.23 | 0.23 |
| 误报时段总数 | 67 | 67 |
