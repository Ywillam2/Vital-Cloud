# tools/eval · 判定规则离线对照实验

> 没有真实患者数据时，用**带真值标签的仿真队列**对比各判定规则：
> 固定人群阈值 → 个体化基线 → 静息门控 → 方向感知单侧 Z → 波动度失稳 V_k → 多参数联合 R_k。
> 结果与假设写在 **`docs/experiment-report.md`**，本目录只有代码和数据生成脚本。

## 怎么跑

依赖：Python 3.8+ 和 numpy（`pip install numpy`）。在本目录下：

```
python run_eval.py                        # 默认 24 名虚拟患者 × 21 天，种子 2026，约 75 秒
python run_eval.py --patients 40 --days 28 --seed 7 --out results_seed7
```

结果写到 `results/`（可用 `--out` 改）：

| 文件 | 内容 |
|---|---|
| `main_table.md` | 主对照表：8 个变体的检出率 / 提前量 / 误报率 |
| `sweep_kSigma.md` | kSigma（阈值倍数）扫描 |
| `sweep_window.md` | windowHours（基线窗口）扫描 |
| `sweep_Kjoint.md` | 联合风险阈值 K_joint 扫描 |
| `sweep_gammaV.md` | 波动度放大比阈值 gammaV 扫描 |
| `sweep_LQ.md` | L-of-Q 持续门控扫描 |
| `episodes.csv` | 每个 episode 的真值时间（小时） |

## 文件

| 文件 | 作用 |
|---|---|
| `simulate.py` | 虚拟患者队列仿真：人群先验 → 个体基线、测量噪声、活动段伪迹、单点离群、缺失、急性加重（前驱期→爬坡→平台→恢复）+ 真值标签；`--export cohort.csv` 导出给 C++ 回放 |
| `algorithms.py` | 判定规则：`RuleConfig`（默认值 = `backend/config.json` 的 alert 段 + 文档 §4–§5 新参数）、基线/波动度计算、各变体告警、报警时段聚类 |
| `run_eval.py` | 跑主对照表 + 参数扫描，算指标、写 markdown/CSV |
| `cpp_replay/` | **C++ 引擎回放 harness**：用真实 `BaselineService::computeBaseline / computeVolatility` + `AlertEngine`（v0.7，`risk.enabled=true`）回放同一份 `cohort.csv`，`DatabaseManager` 用 stub 收集事件（不连 MySQL/MQTT） |
| `compare_cpp.py` | 把 C++ 回放的 `cpp_alerts.tsv` 与 Python 离线镜像（`R1+G+D+V+R`）逐项对照，写 `results/cpp_vs_python.md` |

## C++ 引擎回放（v0.7 校验，对应 `docs/experiment-report.md` §9）

```
python simulate.py --export cohort.csv                  # 24 人 × 21 天，约 23 MB
# 编译 cpp_replay（见 cpp_replay/CMakeLists.txt，需要 Qt6 Core + Sql）
vital-replay --cohort cohort.csv --config ../../../backend/config.example.json --out cpp_alerts.tsv
python compare_cpp.py --tsv cpp_alerts.tsv              # → results/cpp_vs_python.md
```

- 回放是"引擎级"的：同一份 C++ 判定代码 + 小时级重算基线；**不是** MQTT→MySQL→HTTP 的端到端在线跑（那个在 Windows 本机按 README 的 v0.7 验收步骤做）。
- `compare_cpp.py` 默认参数（24 人 / 21 天 / seed 2026）要和导出 `cohort.csv` 时一致。
- 2026-12-29 的回放结果：检出率 / 提前量 / 误报与 Python 镜像逐项一致（100% / +10.6 h / 0.23 时段·人天，误报 67 对 67）。

## 变体名（`run_eval.py` 的 `VARIANTS`）

| 名字 | 含义 |
|---|---|
| `R0` | 固定人群阈值（config 的 population 区间）+ 连续 3 次越界 |
| `R0+G` | 同上 + 静息门控（`activity=walk` 的样本不参与判定） |
| `R1` | 个体化基线（镜像 v0.4：EWMA 中心 + 1.4826×MAD 波动度 + 冷启动加权 + 连续 3 次） |
| `R1+G` | 同上 + 静息门控 |
| `R1+G+D` | 再加方向感知单侧 Z 分数（文档 §5(1)）：SpO₂ 只看低侧，HR/Resp/Temp 只看高侧；条件①`Z>K_single` 或绝对红线 |
| `R1+G+D+V` | 再加条件③：核心指标 `V_k > gammaV` 且 `Z > K_mild` |
| `R1+G+D+R` | 再加条件②：联合风险得分 `R_k > K_joint`（形式一：加权 Z + η·加权(V−1)） |
| `R1+G+D+V+R` | 全量（条件①②③） |

## 指标口径（务必和论文一致）

- **报警时段**：把同一患者的告警时间按"相邻间隔 ≤10 分钟"合并成一段，段首为报警时刻。
- **检出**：报警时刻落在某个 episode 的 `[t_prodrome, t_end]` 内 → 该 episode 被检出。检出率分 全部 / 轻度 / 中重度。
- **提前量** = `t_clin − 首次报警时刻`（小时，正数 = 早于临床显著时刻）；只统计被检出的 episode。
  `t_clin` 是预期变化第一次达到"血氧较基线↓≥3、心率↑≥20、呼吸↑≥6、体温↑≥0.4"之一的时刻。
- **误报**：不在任何 episode 窗口内、且上线满 24 h 之后的报警时段；除以"暴露人天"（总时长 − 首个 24 h − 事件窗口时长）。
- 上线第一个 24 h（冷启动）不计入误报。

## 读代码要注意的 3 个点

1. **这是离线镜像，不是测 C++ 二进制**：`algorithms.py` 的 `compute_baselines` 和 `BaselineService::computeBaseline` 用同一套公式和参数，但这里每小时刷新一次基线（C++ 是 30 秒），小时桶、原始样本回退、冷启动权重、波动度下限都和 `backend/src/baselineservice.cpp` 对齐。
2. **V_k 的估计方式与文档原文不同**：`数学公式.md` 写的是"原始样本 MAD 的短窗/长窗之比"；SpO₂ 是 1% 整数分辨率，直接把 MAD 套在原始样本上会在 0.5 / 1.0 之间跳变、V_k 抖得很厉害，所以这里改成**先按小时算标准差，再在短窗/长窗内对每小时方差求均值后开方**。详见 `algorithms.compute_volatility` 的注释与实验报告"局限"。
3. **仿真假设全在 `simulate.py` 顶部常量和 docstring 里**：人群先验、噪声、伪迹频率、三档加重的偏移量、前驱期 24 h 波动度放大（只对 SpO₂ 放大 1.8 倍）、缺失率等。改这些数字再跑，就得到另一组结果——论文里要么固定并写明，要么做敏感性分析。
