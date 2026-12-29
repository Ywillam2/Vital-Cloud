# tools/tolife · 真实 COPD 数据（TOLIFE）日级回放

> 数据集：**TOLIFE Project · Health Indices Dataset from Clinical Study A**（Zenodo 23263785，CC BY 4.0，v2.0）
> 解压后在 `E:\SourceCode\index`（里面是 `index/kits.csv`、`index/<国家>/<Kit>/<指标>.csv`）。
> 这一套脚本把 TOLIFE 的**日级**指标换算成我们引擎能吃的记录，用真实 C++ 引擎回放一遍，再用它的加重标签算检出 / 误报。

## 1. 这个数据集实际长什么样（读完才写的）

| 项 | 值 |
|---|---|
| 患者（Kit） | 86 位 COPD 患者（德 43 / 西 41 / 意 2）；**有任一日级有效记录的 69 位** |
| 粒度 | **每天一行**（不是连续波形）：SHRI 夜间心率、BRI 夜间呼吸率、PEI 家用肺功能（含 SpO2/HR 点测）、PRVI、MI、EI… |
| 有效数据量 | 日记录合计 **3201 条**，覆盖跨度 13924 天（平均每位患者只有 46 天有记录，缺失很重） |
| 可用指标 | `hr` = SHRI.hr_mean（夜间静息心率，中位 ~49 bpm）<br>`resp` = BRI.rf_mean（夜间呼吸率，中位 ~17）<br>`spo2` = PEI.SpO2（肺功能仪血氧点测，中位 ~95%）<br>**没有体温；没有活动状态；没有分钟级连续值** |
| 加重标签 | `exacerbations_all.csv` 80 条（63 Moderate / 17 Severe），其中 6 条属于 kits.csv 里没有的 Kit；**落在患者数据期内的只有 37 条**（32 条在数据期之后，1 条在之前） |

> 因此：**它不是“大数据量压测”的数据集**（11 MB、3200 条日记录，还不如仿真队列大）。它的价值在于是**真实 COPD 患者**、带临床加重标签，可以做“真实数据上的规则体检”。

## 2. 文件

| 文件 | 作用 |
|---|---|
| `tolife_data.py` | 读 TOLIFE：`load_kits / load_exacerbations / load_daily / build_daily_records`（只认 `index_validity=1 且 data_validity=1` 的行） |
| `export_cohort.py` | 导出 `vital-replay` 的 cohort CSV + meta + exac 标签，时间戳相对每位患者第一天 12:00（`ts = 第d天*86400 + 43200`） |
| `config_daily.json` | **日级适配配置**：相对 1 分钟默认配置只改两处：`alert.windowHours` 360→720（30 天）；`risk.useVolatility` false（V_k 需要“每小时 ≥20 个样本”的小时方差，日级数据算不出） |
| `eval_tolife.py` | 用 `vital-replay` 的输出 + 加重标签算检出 / 提前量 / 误报；并跑一个“固定人群阈值”基线对照 |
| `results/` | 这次跑的结果：`tolifeco_*.csv/tsv`（中间产物）+ `tolife_replay_report.md`（报告） |

## 3. 怎么跑（在 Windows，本目录下）

```
python export_cohort.py --data E:\SourceCode\index
# 编译 tools/eval/cpp_replay（Qt Creator 打开 CMakeLists.txt，或 cmake）→ vital-replay.exe
vital-replay --cohort results\tolifeco_cohort.csv --config config_daily.json --out results\tolifeco_alerts.tsv
python eval_tolife.py --alerts results\tolifeco_alerts.tsv --meta results\tolifeco_meta.csv ^
                      --exac results\tolifeco_exac.csv --cohort results\tolifeco_cohort.csv --config config_daily.json ^
                      --out results\tolife_replay_report.md
```

`export_cohort.py` 输出在 `results/`：`tolifeco_cohort.csv`、`tolifeco_meta.csv`、`tolifeco_exac.csv`。

## 4. 这次的结果（2026-12-29，初版）

详见 `results/tolife_replay_report.md`，摘要：

- **84 条预警，只在 6 / 69 位患者**：SPA-010 50、SPA-032 23、GER-028 7、SPA-017 2、GER-014 1、SPA-044 1
- 其中 **52 条是绝对红线触发的**（`SpO2 < 88%` 红线；z ≤ 3.0 但条件①成立），集中在 SPA-010、SPA-032 —— **慢性低氧患者几乎天天红线**
- 可评估加重 37 次，**检出 4 次（10.8%）**，平均提前量 +3.2 天（+2 / −1 / +5 / +7）
  - 只有 22 次加重在窗口（加重前 7 天 ~ 后 1 天）内**有过任何一条记录**；这 22 次里检出 4 次
- 误报时段 44 段 / 暴露 12666 人天 = **0.003 段/人天**
- 对照（固定人群阈值 + 连续 3 次越界）：603 条预警 / 28 位患者，同为检出 4 / 37，误报 172 段（0.014 段/人天）
- 30 天窗口内能凑到 ≥20 条有效天的患者只有 **20 / 69**，其余一直在冷启动加权过渡态

## 5. 怎么读这些数字（别夸大）

1. **检出率低不代表引擎差**：TOLIFE 的“加重”只有日期没有发病时刻；37 条可评估加重里有 15 条在窗口内连一条数据都没有（缺测）；有数据的 22 次里检出 4 次。这个数据集本身并没有足够密度的生理信号。
2. **最值得写进论文的发现是“红线误报”**：v0.7 的绝对红线（静息 SpO2 < 88%）在慢性低氧患者身上会稳定地每天报警（SPA-010 一个人 50 条、无加重标签）。这正是开题里说的“以 95% 为界，常年 88% 的人会全天误报”——**我们自己的红线也有同一个毛病**。下一步该把红线改成“相对个人基线的下降”或者“红线 + 持久化”。
3. **不能直接和仿真实验的 100% / 0.23 对比**：仿真里 1 分钟一条、有 4 个指标、有活动门控；TOLIFE 是日级、3 个指标、无活动。两边口径不同，只能各自成文。
4. **V_k 在日级数据上是关闭的**（每小时 ≥20 个样本才算小时方差），`useVolatility=false`。这是日级适配的硬限制。

## 6. 顺手修的一个 bug

回放时发现：条件① 由“绝对红线”而不是 `Z > kSingle` 触发时，`message` 里仍然写“单指标超限 Z=0.6>3.0”。
已在 `backend/src/alertengine.cpp` 的文案生成处区分：红线触发时写“绝对红线（静息血氧 <88% 或 体温 ≥38.5℃）”，Z 超限与红线同时命中时补一句“同时命中绝对红线”。
（此改动只影响 `message` 文本，不影响 `trigger_rule` / 判定逻辑；`tools/eval/compare_cpp.py` 不比对 message，回放结果不受影响。）
