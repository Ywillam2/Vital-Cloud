"""把 `vital-replay` 在 TOLIFE 日级数据上的回放结果，对照 TOLIFE 的加重标签算一遍指标。

用法（本目录下，跑完 export_cohort.py + vital-replay 之后）：
    python eval_tolife.py --alerts results/tolifeco_alerts.tsv \
                          --meta results/tolifeco_meta.csv \
                          --exac results/tolifeco_exac.csv \
                          --cohort results/tolifeco_cohort.csv \
                          --config config_daily.json \
                          --out results/tolife_replay_report.md

指标口径（日级版，和仿真实验 docs/experiment-report.md §4 对应但按“天”计）：
  · 可评估加重 = 加重日期落在该患者有数据的日期范围内（first_date ≤ D ≤ last_date）
  · 检出   = 加重日期前 `--before` 天到后 `--after` 天之内出现过至少一条预警
  · 提前量 = 加重日期 − 该窗口内第一条预警的日期（天；正 = 提前，负 = 加重之后才报）
  · 报警时段 = 同一患者相邻间隔 ≤ `--gap` 天的预警合并成一段
  · 误报时段 = 不在任何加重窗口内、且在 `--warmup` 天冷启动期之后的报警时段
  · 误报 / 人天 = 误报时段 ÷ 暴露人天（总跨度 − 冷启动天数 − 所有加重窗口的天数）

另外用同一份日级记录算一个「固定人群阈值」基线（population 区间 + 连续 3 次越界，双侧），
和 v0.7 联合判定引擎的结果并排放在报告里（`--cohort` 才会算）。
"""

from __future__ import annotations

import argparse
import csv
import datetime
import json
import os
from collections import defaultdict


def parse_args():
    ap = argparse.ArgumentParser(description="评估 TOLIFE 日级回放结果")
    ap.add_argument("--alerts", required=True, help="vital-replay 输出的 TSV")
    ap.add_argument("--meta", required=True)
    ap.add_argument("--exac", required=True)
    ap.add_argument("--cohort", default="", help="可选：tolifeco_cohort.csv，用来算固定阈值基线")
    ap.add_argument("--config", default="config_daily.json", help="取 population 区间用")
    ap.add_argument("--before", type=int, default=7, help="加重前多少天内报警算检出（默认 7）")
    ap.add_argument("--after", type=int, default=1, help="加重后多少天内报警也算检出（默认 1）")
    ap.add_argument("--gap", type=int, default=1, help="相邻预警间隔 ≤ gap 天合并为一个报警时段")
    ap.add_argument("--warmup", type=int, default=14, help="每位患者上线后多少天算冷启动（不计误报）")
    ap.add_argument("--out", default="")
    return ap.parse_args()


def load_meta(path):
    out = {}
    with open(path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            out[r["patient"]] = {
                "base": datetime.date.fromisoformat(r["base_date"]),
                "first": datetime.date.fromisoformat(r["first_date"]),
                "last": datetime.date.fromisoformat(r["last_date"]),
                "span": int(r["n_days_span"]),
                "n_records": int(r["n_records"]),
            }
    return out


def load_exac(path):
    out = defaultdict(list)
    with open(path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            out[r["patient"]].append({"date": datetime.date.fromisoformat(r["date"]), "type": r["type"]})
    return out


def load_alerts(path, meta):
    """返回 {patient: [{'day': date, 'level': int, 'rule': str, 'z': float, ...}]}；ts → 日期 = base + ts//86400。"""
    out = defaultdict(list)
    if not os.path.exists(path):
        return out
    with open(path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh, delimiter="\t"):
            p = r["patient"]
            if p not in meta:
                continue
            ts = int(r["ts"])
            day = meta[p]["base"] + datetime.timedelta(days=ts // 86400)
            out[p].append({
                "patient": p, "day": day, "ts": ts, "metric": r.get("metric", ""), "type": r.get("alert_type", ""),
                "level": int(r.get("level", 1)), "rule": r.get("trigger_rule", ""),
                "z": float(r.get("z_score", 0) or 0), "risk": float(r.get("risk_score", 0) or 0),
            })
    return out


def cluster_days(days, gap_days):
    """把日期排序后按相邻间隔 ≤ gap 天合并 → 每段的首日列表。"""
    ds = sorted(set(days))
    starts = []
    for d in ds:
        if not starts or (d - starts[-1][-1]).days > gap_days:
            starts.append([d])
        else:
            starts[-1].append(d)
    return [seg[0] for seg in starts]


def evaluate(alerts_by_patient, meta, exac, before, after, gap, warmup, rec_days=None):
    """返回统计 dict + 每个加重事件明细。"""
    window_has_data = {}
    total_span = 0
    warmup_days = 0
    event_window_days = 0
    in_span_events = []
    detected = []
    false_clusters = 0

    for p, m in meta.items():
        total_span += m["span"]
        warm = min(warmup, m["span"])
        warmup_days += warm

        # 该患者所有加重（只看落在数据期内的）
        events = [e for e in exac.get(p, []) if m["first"] <= e["date"] <= m["last"]]
        windows = []
        used_days = set()
        for e in events:
            w0 = e["date"] - datetime.timedelta(days=before)
            w1 = e["date"] + datetime.timedelta(days=after)
            windows.append((w0, w1))
            used_days.update(w0 + datetime.timedelta(days=i) for i in range((w1 - w0).days + 1))
            in_span_events.append((p, e))
        # 事件窗口只算落在跨度内的天数
        wdays = sum(1 for d in used_days if m["first"] <= d <= m["last"])
        event_window_days += wdays

        # 检出：窗口内有没有预警
        al = alerts_by_patient.get(p, [])
        for e in events:
            if rec_days is not None:
                w0 = e["date"] - datetime.timedelta(days=before)
                w1 = e["date"] + datetime.timedelta(days=after)
                window_has_data[(p, e["date"])] = any(w0 <= dd <= w1 for dd in rec_days.get(p, ()))
            w0 = e["date"] - datetime.timedelta(days=before)
            w1 = e["date"] + datetime.timedelta(days=after)
            hit = [a for a in al if w0 <= a["day"] <= w1]
            if hit:
                first = min(a["day"] for a in hit)
                detected.append({"patient": p, "date": e["date"], "type": e["type"],
                                 "first_alert": first, "lead_days": (e["date"] - first).days,
                                 "window_has_data": bool(window_has_data.get((p, e["date"]), False))})

        # 报警时段 + 误报时段
        starts = cluster_days([a["day"] for a in al], gap)
        for s in starts:
            in_any = any(w0 <= s <= w1 for (w0, w1) in windows)
            in_warmup = (s - m["first"]).days < warmup
            if not in_any and not in_warmup:
                false_clusters += 1

    exposure = max(1, total_span - warmup_days - event_window_days)
    return {
        "patients": len(meta),
        "total_span_days": total_span,
        "warmup_days": warmup_days,
        "event_window_days": event_window_days,
        "exposure_days": exposure,
        "in_span_events": in_span_events,
        "detected": detected,
        "false_clusters": false_clusters,
    }


# ---------------------------------------------------------------------------
# 固定人群阈值基线（双侧 population 区间 + 连续 3 次越界）—— 只在给了 --cohort 时算
# ---------------------------------------------------------------------------

def fixed_threshold_alerts(cohort_path, meta_path, pop, L=3, Q=3):
    """返回 {patient: [date]}。

    与 tools/eval/algorithms.py 的 R0 同口径：每个指标单独看，连续 Q 个有效样本里 ≥L 个越界 → 报警。
    日级数据下“样本” = 有该指标的那一天（中间没数据的天不算也不补齐）。
    """
    meta = {}
    with open(meta_path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            meta[r["patient"]] = datetime.date.fromisoformat(r["base_date"])

    series = defaultdict(lambda: defaultdict(list))   # patient → metric → [(day, value)]
    with open(cohort_path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            day = meta[r["patient"]] + datetime.timedelta(days=int(r["ts"]) // 86400)
            for m in ("spo2", "hr", "resp", "temp"):
                v = r.get(m, "")
                if v != "":
                    series[r["patient"]][m].append((day, float(v)))

    out = defaultdict(list)
    for p, ms in series.items():
        for m, s in ms.items():
            if m not in pop:
                continue
            lo, hi = pop[m]
            s.sort()
            hits = []   # 0/1 per valid sample
            for day, v in s:
                hits.append(1 if (v < lo or v > hi) else 0)
            for i in range(len(s)):
                if sum(hits[max(0, i - Q + 1): i + 1]) >= L:
                    out[p].append(s[i][0])
    return out


def main():
    args = parse_args()
    meta = load_meta(args.meta)
    exac = load_exac(args.exac)
    alerts = load_alerts(args.alerts, meta)

    rec_days = None
    if args.cohort and os.path.exists(args.cohort):
        rec_days = defaultdict(set)
        with open(args.cohort, newline="", encoding="utf-8") as fh:
            for r in csv.DictReader(fh):
                rec_days[r["patient"]].add(meta[r["patient"]]["base"] + datetime.timedelta(days=int(r["ts"]) // 86400))
    ev = evaluate(alerts, meta, exac, args.before, args.after, args.gap, args.warmup, rec_days)
    n_events = len(ev["in_span_events"])
    n_det = len(ev["detected"])

    # 预警画像
    all_alerts = [a for lst in alerts.values() for a in lst]
    by_rule = defaultdict(int)
    for a in all_alerts:
        by_rule[a["rule"]] += 1
    redline = [a for a in all_alerts if "single" in a["rule"] and a["z"] <= 3.0]
    by_patient = sorted(((p, len(a)) for p, a in alerts.items()), key=lambda x: -x[1])

    lines = []
    A = lines.append
    A("# TOLIFE 日级数据 · vital-replay 回放结果（初版）")
    A("")
    A(f"- 数据：TOLIFE Health Indices Dataset (Clinical Study A, v2.0)，{ev['patients']} 位患者有日级记录，"
      f"共 {sum(m['n_records'] for m in meta.values())} 条日记录，合计跨度 {ev['total_span_days']} 天")
    A("- 映射：hr = SHRI.hr_mean（夜间静息心率），resp = BRI.rf_mean（夜间呼吸率），spo2 = PEI.SpO2（家用肺功能仪点测）；"
      "无体温、无活动状态（全按 still）")
    A("- 引擎：`tools/eval/cpp_replay` 的 `vital-replay`，真实 C++ `BaselineService` + `AlertEngine`（v0.7 联合判定，risk.enabled=true）")
    A("- 配置：`tools/tolife/config_daily.json`（相对 1 分钟默认配置只改两处：windowHours 360→720 即 30 天；useVolatility=false）")
    A(f"- 评估口径：加重前 {args.before} 天 ~ 后 {args.after} 天内有预警算检出；冷启动 {args.warmup} 天；报警时段 gap ≤ {args.gap} 天")
    A("")
    A("## 1. 引擎输出")
    A("")
    A(f"- 预警事件 **{len(all_alerts)} 条**，出现在 **{len(alerts)} 位患者**（其余 {ev['patients'] - len(alerts)} 位无预警）")
    A("- 分布：" + "，".join(f"{p} {n} 条" for p, n in by_patient[:10]))
    A("- 触发规则：" + "，".join(f"{k} {v} 条" for k, v in sorted(by_rule.items())))
    A(f"- 其中 **{len(redline)} 条是绝对红线触发的**（z ≤ 3.0 但触发规则含 single → 由 SpO2 < 88% 红线触发，不是 Z 超限；"
      f"集中在 {', '.join(sorted(set(a['patient'] for a in redline)))}）")
    A("")
    A("## 2. 对加重标签：检出")
    A("")
    A(f"- 可评估加重（日期落在患者数据期内）：**{n_events}** 次")
    if n_events:
        A(f"- 检出：**{n_det} / {n_events} = {100.0 * n_det / n_events:.1f}%**")
    if ev["detected"]:
        leads = [d["lead_days"] for d in ev["detected"]]
        A(f"- 检出事件的平均提前量：{sum(leads) / len(leads):+.1f} 天（逐条：{', '.join(f'{x:+d}' for x in leads)}）")
        A("")
        A("| 患者 | 加重日期 | 类型 | 首次预警 | 提前(天) |")
        A("|---|---|---|---|---|")
        for d in ev["detected"]:
            A(f"| {d['patient']} | {d['date']} | {d['type']} | {d['first_alert']} | {d['lead_days']:+d} |")
    # 基线能不能“个体化”：30 天窗口内最多能凑到多少条有效天（≥ minSamples 才会 personalized）
    if rec_days is not None:
        with open(args.config, encoding="utf-8") as fh:
            cfg_early = json.load(fh)
        min_samples = int(cfg_early["alert"].get("minSamples", 20))
        window_days = int(cfg_early["alert"].get("windowHours", 360)) // 24
        best = []
        for p, ds in rec_days.items():
            sd = sorted(int((d - meta[p]["base"]).days) for d in ds)
            best.append(max((sum(1 for x in sd if 0 <= y - x < window_days) for y in sd), default=0))
        reach = sum(1 for b in best if b >= min_samples)
        A(f"- 基线能否个体化：{window_days} 天窗口内能凑到 ≥{min_samples} 条有效天的患者 **{reach} / {len(meta)}**（其余一直在冷启动加权过渡态）")
    # 只有“窗口内至少有一天数据”的加重，才有机会被检出
    if rec_days is not None:
        opportunity = 0
        detected_with_data = 0
        for (p, e) in ev["in_span_events"]:
            w0 = e["date"] - datetime.timedelta(days=args.before)
            w1 = e["date"] + datetime.timedelta(days=args.after)
            if any(w0 <= dd <= w1 for dd in rec_days.get(p, ())):
                opportunity += 1
        detected_with_data = sum(1 for d in ev["detected"] if d.get("window_has_data", False))
        A("")
        A(f"- 其中有“窗口内至少 1 条记录”（有机会检出）的加重：**{opportunity}** 次；在这些加重的检出 **{detected_with_data}/{opportunity}**")
    A("")
    A("## 3. 误报")
    A("")
    A(f"- 误报时段（不在任何加重窗口内、且过了 {args.warmup} 天冷启动）：**{ev['false_clusters']}** 段")
    A(f"- 暴露人天：{ev['exposure_days']} 天（总跨度 {ev['total_span_days']} − 冷启动 {ev['warmup_days']} − 加重窗口 {ev['event_window_days']}）")
    A(f"- 误报 / 人天：**{ev['false_clusters'] / ev['exposure_days']:.3f}**")

    # 固定阈值基线
    if args.cohort and os.path.exists(args.cohort) and os.path.exists(args.config):
        with open(args.config, encoding="utf-8") as fh:
            cfg = json.load(fh)
        pop = {k: (v["low"], v["high"]) for k, v in cfg["alert"]["population"].items()}
        fixed_days = fixed_threshold_alerts(args.cohort, args.meta, pop)
        fixed = {k: [{"day": d} for d in v] for k, v in fixed_days.items()}
        fv = evaluate(fixed, meta, exac, args.before, args.after, args.gap, args.warmup, rec_days)
        fn = len(fv["in_span_events"])
        fd = len(fv["detected"])
        A("")
        A("## 4. 对照：固定人群阈值（双侧 population 区间 + 连续 3 次越界）")
        A("")
        A(f"- 预警：{sum(len(v) for v in fixed_days.values())} 条，{len(fixed_days)} 位患者")
        A(f"- 检出：{fd} / {fn} = {100.0 * fd / fn:.1f}%" if fn else "- 检出：—")
        A(f"- 误报时段：{fv['false_clusters']}，误报 / 人天：{fv['false_clusters'] / fv['exposure_days']:.3f}")
        fdet = sum(1 for d in fv["detected"] if d.get("window_has_data", False))
        A(f"- 在“窗口内有记录”的加重中检出：{fdet}")

    text = "\n".join(lines) + "\n"
    if args.out:
        os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
        with open(args.out, "w", encoding="utf-8") as fh:
            fh.write(text)
    print(text)


if __name__ == "__main__":
    main()
