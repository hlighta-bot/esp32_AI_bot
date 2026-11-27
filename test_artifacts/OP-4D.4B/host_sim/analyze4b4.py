#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""OP-4D.4B.4 同源仿真 CSV 分析：抽出通过标准所需的关键证据行"""
import csv, os, sys

OUT = "/tmp/sim4b4_out"

def load(tag, sid):
    p = os.path.join(OUT, tag, sid + ".csv")
    rows = []
    with open(p, newline="", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            rows.append(r)
    return rows

def show(tag, sid, t_from, t_to, only=None, limit=40):
    rows = load(tag, sid)
    print("---- %s %s  [%.0f, %.0f] ms ----" % (tag, sid, t_from, t_to))
    print("t_ms  ev    ns   dt_us  raw    est    applied cnt prv dir  step   upd drop rng clr reason")
    n = 0
    for r in rows:
        t = float(r["t_ms"])
        if t < t_from or t > t_to:
            continue
        if only and r["event"] not in only:
            continue
        print("%6.0f %-4s %5s %6s %6s %6s %7s %3s %3s %3s %6s %3s %4s %3s %3s %s" % (
            t, r["event"], r["ns"], r["dt_us"], r["fs_raw"], r["fs_est"], r["fs_applied"],
            r["trend_cnt"], r["trend_cnt_prev"], r["trend_dir"], r["step_q16"],
            r["rate_updates"], r["win_drops"], r["win_range"], r["fs_clamp"],
            r["trend_clear_reason"]))
        n += 1
        if n >= limit:
            print("...")
            break
    print()

if __name__ == "__main__":
    tag = sys.argv[1] if len(sys.argv) > 1 else "AFTER"
    which = sys.argv[2] if len(sys.argv) > 2 else "all"

    if which in ("all", "S12"):
        show(tag, "S12", 4800, 9000, limit=60)
    if which in ("all", "S2"):
        show(tag, "S2", 4800, 9000, limit=60)
    if which in ("all", "S11"):
        show(tag, "S11", 4800, 7600)
    if which in ("all", "S6"):
        show(tag, "S6", 4900, 6400)
    if which in ("all", "S7"):
        show(tag, "S7", 4900, 6400)
    if which in ("all", "S5"):
        show(tag, "S5", 4900, 9000, limit=60)
    if which in ("all", "S3"):
        show(tag, "S3", 7900, 9000)
    if which in ("all", "S10"):
        show(tag, "S10", 4900, 7000, limit=50)
