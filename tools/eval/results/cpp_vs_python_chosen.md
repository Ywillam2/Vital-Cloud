# C++ 引擎回放 vs Python 离线镜像

- 队列：24 名虚拟患者 × 21 天，1 分钟采样，种子 2026
- 判定配置：择优配置（final_config：kJoint 1.5 / gammaV 1.2 / gate 4-5）
- Python 变体：`R1+G+D+V+R`（`tools/eval/algorithms.py` 的离线镜像）
- C++ 回放：`tools/eval/cpp_replay/` —— 真实 `BaselineService::computeBaseline` / `computeVolatility` + `AlertEngine`（risk.enabled=true），数据库用 stub 收集事件

| 指标 | Python 离线镜像 | C++ 引擎回放 |
|---|---|---|
| 检出率（全部） | 100.0% | 100.0% |
| 检出率（轻度） | 100.0% | 100.0% |
| 检出率（中/重度） | 100.0% | 100.0% |
| 平均提前量（h） | +13.7 | +13.7 |
| 早于临床时刻占比 | 100% | 100% |
| 误报时段 / 人天 | 0.08 | 0.08 |
| 误报时段总数 | 22 | 22 |
