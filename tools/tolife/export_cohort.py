"""把 TOLIFE 日级指标导出成 `vital-replay`（tools/eval/cpp_replay）能吃的 cohort CSV。

用法（本目录下）：
    python export_cohort.py --data E:\\SourceCode\\index --out tolifeco_cohort.csv

产物：
    tolifeco_cohort.csv   patient, ts, spo2, hr, resp, temp, activity   （列与 simulate.py --export 相同）
    tolifeco_meta.csv     patient, base_date, first_date, last_date, n_records, n_hr, n_resp, n_spo2
    tolifeco_exac.csv     patient, date, type, day_from_base            （加重标签，day_from_base 相对 base_date）

时间戳（ts）怎么来：每条 cohort 的 ts 不从 1970 起算，而是 **相对该患者第一条记录当天中午 12:00** 的秒数
（第 d 天 → ts = d*86400 + 43200），`vital-replay` 的逐小时循环只跑患者自己的跨度，不会白白循环几十万小时。
换算回日期：date = base_date + floor(ts / 86400)（base_date 在 tolifeco_meta.csv）。

字段映射（见 tolife_data.py 顶部说明）：
    hr   = SHRI.hr_mean   （夜间静息心率；取整）
    resp = BRI.rf_mean    （夜间呼吸率；取整）
    spo2 = PEI.SpO2       （家用肺功能仪血氧点测；整数）
    temp = 空（数据集没有体温）
    activity = still      （SHRI/BRI 是睡眠期间；全部按静息）
"""

from __future__ import annotations

import argparse
import csv
import datetime
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tolife_data import (build_daily_records, find_index_root, load_daily,  # noqa: E402
                         load_exacerbations, load_kits)

FIELDS = ["patient", "ts", "spo2", "hr", "resp", "temp", "activity"]


def parse_args():
    ap = argparse.ArgumentParser(description="导出 TOLIFE → vital-replay cohort.csv")
    ap.add_argument("--data", default=r"E:\SourceCode\index", help="TOLIFE 解压目录")
    ap.add_argument("--out", default="tolifeco_cohort.csv")
    ap.add_argument("--meta", default="tolifeco_meta.csv")
    ap.add_argument("--exac", default="tolifeco_exac.csv")
    ap.add_argument("--kits", default="", help="可选：逗号分隔的 Kit-ID 白名单")
    return ap.parse_args()


def main():
    args = parse_args()
    root = find_index_root(args.data)
    kits = load_kits(root)
    exac = load_exacerbations(root)
    daily = load_daily(root)
    records = build_daily_records(daily)

    whitelist = [k.strip() for k in args.kits.split(",") if k.strip()] or None
    if whitelist:
        records = [r for r in records if r.kit in whitelist]
        daily = {k: v for k, v in daily.items() if k in whitelist}

    # 每个患者自己的 base_date = 第一条记录的日期
    base = {}
    for r in records:
        if r.kit not in base or r.date < base[r.kit]:
            base[r.kit] = r.date

    def ts_of(kit: str, day: str) -> int:
        d0 = datetime.date.fromisoformat(base[kit])
        d = datetime.date.fromisoformat(day)
        return (d - d0).days * 86400 + 43200   # 当天 12:00

    # ---------- cohort.csv ----------
    with open(args.out, "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(FIELDS)
        for r in records:
            w.writerow([
                r.kit, ts_of(r.kit, r.date),
                "" if r.spo2 is None else str(int(round(r.spo2))),
                "" if r.hr is None else str(int(round(r.hr))),
                "" if r.resp is None else str(int(round(r.resp))),
                "",            # temp：TOLIFE 没有
                "still",       # activity：睡眠/静息
            ])

    # ---------- meta.csv ----------
    with open(args.meta, "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(["patient", "base_date", "first_date", "last_date", "n_days_span",
                    "n_records", "n_hr", "n_resp", "n_spo2", "exac_total"])
        for kit in sorted(daily):
            days = sorted(daily[kit])
            n_hr = sum(1 for d in days if "hr" in daily[kit][d])
            n_resp = sum(1 for d in days if "resp" in daily[kit][d])
            n_spo2 = sum(1 for d in days if "spo2" in daily[kit][d])
            span = (datetime.date.fromisoformat(days[-1]) - datetime.date.fromisoformat(days[0])).days + 1
            n_ex = sum(1 for e in exac if e["kit"] == kit)
            w.writerow([kit, base[kit], days[0], days[-1], span, len(days), n_hr, n_resp, n_spo2, n_ex])

    # ---------- exac.csv ----------
    with open(args.exac, "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(["patient", "date", "type", "day_from_base"])
        for e in exac:
            if e["kit"] not in base:
                continue
            d0 = datetime.date.fromisoformat(base[e["kit"]])
            d = datetime.date.fromisoformat(e["date"])
            w.writerow([e["kit"], e["date"], e["type"], (d - d0).days])

    print(f"cohort: {len(records)} 条日记录 / {len(base)} 位患者 → {args.out}")
    print(f"meta:   {args.meta}\nexac:   {args.exac}（{sum(1 for e in exac if e['kit'] in base)} 条）")


if __name__ == "__main__":
    main()
