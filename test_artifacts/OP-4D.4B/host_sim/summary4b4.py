#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""OP-4D.4B.4 场景汇总：事件/趋势清零原因分布/收敛窗口数"""
import csv, os, sys, glob

OUT = "/tmp/sim4b4_out"

def summarize(tag):
    print("############ %s ############" % tag)
    files = sorted(glob.glob(os.path.join(OUT, tag, "*.csv")))
    for p in files:
        sid = os.path.basename(p)[:-4]
        rows = list(csv.DictReader(open(p, newline="", encoding="utf-8")))
        if not rows:
            print("%-8s 无数据" % sid)
            continue
        win = [r for r in rows if r["event"] == "WIN"]
        drp = [r for r in rows if r["event"] == "DROP"]
        reasons = {}
        for r in rows:
            reasons[r["trend_clear_reason"]] = reasons.get(r["trend_clear_reason"], 0) + 1
        fast = reasons.get("快速跟随生效-清零", 0)
        maxc = max(int(r["trend_cnt"]) for r in rows)
        # 折算收敛窗口数：阶跃后（t>=5000）第一个快速跟随窗口前的 WIN 数
        print("== %s ==" % sid)
        print("  事件行数: %d (WIN=%d, DROP=%d)  maxTrendCnt=%d  fastFollow=%d"
              % (len(rows), len(win), len(drp), maxc, fast))
        print("  末态: raw=%s est=%s applied=%s step=%s upd=%s short=%s drops=%s range=%s qEnter=%s qEnd=%s"
              % (rows[-1]["fs_raw"], rows[-1]["fs_est"], rows[-1]["fs_applied"], rows[-1]["step_q16"],
                 rows[-1]["rate_updates"], rows[-1]["win_short"], rows[-1]["win_drops"],
                 rows[-1]["win_range"], rows[-1]["quar_enter"], rows[-1]["quar_end"]))
        top = sorted(reasons.items(), key=lambda kv: -kv[1])
        print("  清零/原因分布: " + "; ".join("%s=%d" % (k, v) for k, v in top if v))
        print()

if __name__ == "__main__":
    for t in sys.argv[1:] or ["AFTER"]:
        summarize(t)
