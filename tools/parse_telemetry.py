#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把串口日志（固件 CSV / MQTT JSON）整理成 CSV + 论文可用的分析摘要。

用法：
    python tools/parse_telemetry.py                  # 处理 data/sessions 下全部 .log
    python tools/parse_telemetry.py --dir xxx --out yyy
    python tools/parse_telemetry.py --file data/sessions/20261203_1430.log

输入行格式（三选一，同一文件可混排）：
    HH:mm:ss.fff|D,ts_ms,mode,j1,j2,j3,ax,ay,az,peak,shift,t100,rh100,dtdt100,drhdt100,n10,log,net,alarm
    HH:mm:ss.fff|E,ts_ms,ev,value_milli,level
    HH:mm:ss.fff|museum001/telem {"t":24.1,...}
纯标准库，不需要 pandas。
"""
import argparse
import csv
import json
import os
import re
import sys

EV_NAMES = {
    0: "NONE", 1: "VIB_J1", 2: "VIB_J2", 3: "VIB_J3",
    4: "ENV_ABNORMAL", 5: "PIR", 6: "REED_OPEN", 7: "CMD", 8: "MODE_TOGGLE",
}

PREFIX_RE = re.compile(r"^\d{2}:\d{2}:\d{2}\.\d{3}\|")


def strip_prefix(line):
    return PREFIX_RE.sub("", line, count=1).strip()


def parse_file(path):
    d_rows, e_rows, j_rows = [], [], []
    with open(path, "r", encoding="utf-8-sig", errors="ignore") as fh:
        for raw in fh:
            line = strip_prefix(raw.rstrip("\n"))
            if not line or line.startswith("#"):
                continue
            if line.startswith("D,"):
                parts = line.split(",")
                if len(parts) < 19:
                    continue
                try:
                    vals = [int(x) for x in parts[1:]]
                except ValueError:
                    continue
                d_rows.append(vals)
            elif line.startswith("E,"):
                parts = line.split(",")
                if len(parts) < 5:
                    continue
                try:
                    e_rows.append([int(x) for x in parts[1:5]])
                except ValueError:
                    continue
            elif "{" in line:
                body = line[line.find("{"):]
                try:
                    obj = json.loads(body)
                except ValueError:
                    continue
                j_rows.append(obj)
    return d_rows, e_rows, j_rows


D_COLS = ["ts_ms", "mode", "j1", "j2", "j3", "ax", "ay", "az", "peak",
          "shift", "t100", "rh100", "dtdt100", "drhdt100", "n10", "log_cnt",
          "net_up", "alarm"]


def write_csv(path, header, rows):
    with open(path, "w", newline="", encoding="utf-8-sig") as fh:
        w = csv.writer(fh)
        w.writerow(header)
        w.writerows(rows)


def fmt(v, scale):
    return "{0:.2f}".format(v / scale)


def summarize(name, d_rows, e_rows, j_rows):
    lines = []
    lines.append("# 测试摘要：{}".format(name))
    lines.append("")
    if d_rows:
        first, last = d_rows[0], d_rows[-1]
        dur_s = (last[0] - first[0]) / 1000.0
        lines.append("## 1. 采样概况")
        lines.append("")
        lines.append("| 项 | 值 |")
        lines.append("| --- | --- |")
        lines.append("| 采样时长 | {:.1f} s ({:.2f} min) |".format(dur_s, dur_s / 60.0))
        lines.append("| 1Hz 快照条数 | {} |".format(len(d_rows)))
        lines.append("| 平均采样间隔 | {:.0f} ms |".format(
            (last[0] - first[0]) / max(len(d_rows) - 1, 1)))
        net_ratio = sum(1 for r in d_rows if r[16] == 1) / float(len(d_rows))
        alarm_ratio = sum(1 for r in d_rows if r[17] == 1) / float(len(d_rows))
        lines.append("| 网络在线占比 | {:.1f}% |".format(net_ratio * 100))
        lines.append("| 报警状态占比 | {:.1f}% |".format(alarm_ratio * 100))
        lines.append("")

        # 模式时间轴
        changes = []
        cur = None
        for r in d_rows:
            m = "OPEN" if r[1] == 1 else "CLOSED"
            if m != cur:
                changes.append("{}s -> {}".format(r[0] / 1000.0, m))
                cur = m
        lines.append("## 2. 模式时间轴")
        lines.append("")
        lines.append(" → ".join(changes) if changes else "无记录")
        lines.append("")

        # 判据
        j1 = sum(1 for r in d_rows if r[2])
        j2 = sum(1 for r in d_rows if r[3])
        j3 = sum(1 for r in d_rows if r[4])
        peak_max = max(r[8] for r in d_rows) / 1000.0
        shift_max = max(r[9] for r in d_rows) / 1000.0
        blank = [r for r in d_rows if r[6] != 0 or r[7] != 0 or r[5] != 0]
        lines.append("## 3. 微动判据")
        lines.append("")
        lines.append("| 指标 | 值 |")
        lines.append("| --- | --- |")
        lines.append("| J1 触发秒数 | {} |".format(j1))
        lines.append("| J2 触发秒数 | {} |".format(j2))
        lines.append("| J3 触发秒数 | {} |".format(j3))
        lines.append("| 1s 峰值最大 | {:.3f} g |".format(peak_max))
        lines.append("| 静态偏移最大 | {:.3f} g |".format(shift_max))
        if blank:
            ax = sum(r[5] for r in blank) / float(len(blank)) / 1000.0
            ay = sum(r[6] for r in blank) / float(len(blank)) / 1000.0
            az = sum(r[7] for r in blank) / float(len(blank)) / 1000.0
            lines.append("| 平均加速度 (g) | ax={:.3f}, ay={:.3f}, az={:.3f} |".format(ax, ay, az))
        else:
            lines.append("| 平均加速度 | 无有效帧 |")
        lines.append("")

        # 微环境
        t_vals = [r[10] for r in d_rows]
        rh_vals = [r[11] for r in d_rows]
        lines.append("## 4. 微环境")
        lines.append("")
        lines.append("| 指标 | 值 |")
        lines.append("| --- | --- |")
        lines.append("| 温度范围 | {} ~ {} ℃ |".format(fmt(min(t_vals), 100), fmt(max(t_vals), 100)))
        lines.append("| 湿度范围 | {} ~ {} %RH |".format(fmt(min(rh_vals), 100), fmt(max(rh_vals), 100)))
        lines.append("| dT/dt 绝对值最大 | {:.2f} ℃/min |".format(
            max(abs(r[12]) for r in d_rows) / 100.0))
        lines.append("| dRH/dt 绝对值最大 | {:.2f} %RH/min |".format(
            max(abs(r[13]) for r in d_rows) / 100.0))
        lines.append("| 10s 短事件数最大 | {} |".format(max(r[14] for r in d_rows)))
        lines.append("")

    if e_rows:
        lines.append("## 5. 报警事件清单")
        lines.append("")
        lines.append("| ts_ms | 事件 | 数值 | 级别 |")
        lines.append("| --- | --- | --- | --- |")
        for ts, ev, val, lvl in sorted(e_rows, key=lambda x: x[0]):
            lines.append("| {} | {} | {:.3f} | {} |".format(
                ts, EV_NAMES.get(ev, str(ev)), val / 1000.0, lvl))
        lines.append("")
        lines.append("事件计数：")
        for ev in sorted(set(r[1] for r in e_rows)):
            cnt = sum(1 for r in e_rows if r[1] == ev)
            lines.append("- {}: {} 次".format(EV_NAMES.get(ev, str(ev)), cnt))
        lines.append("")

    if j_rows:
        lines.append("## 6. MQTT 遥测")
        lines.append("")
        lines.append("- 条数：{}".format(len(j_rows)))
        keys = set()
        for o in j_rows:
            keys.update(o.keys())
        lines.append("- 字段：{}".format(", ".join(sorted(keys))))
        if all("t" in o for o in j_rows):
            ts = [o["t"] for o in j_rows]
            lines.append("- 温度范围：{} ~ {} ℃".format(min(ts), max(ts)))
        lines.append("")

    if not (d_rows or e_rows or j_rows):
        lines.append("没有解析到有效数据，检查波特率 115200 与 USART1 接线。")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default=os.path.join("data", "sessions"))
    ap.add_argument("--out", default=os.path.join("data", "exports"))
    ap.add_argument("--file", default=None)
    args = ap.parse_args()

    if not os.path.isdir(args.out):
        os.makedirs(args.out)

    files = [args.file] if args.file else \
        [os.path.join(args.dir, f) for f in sorted(os.listdir(args.dir))
         if f.lower().endswith((".log", ".txt"))] if os.path.isdir(args.dir) else []

    if not files:
        print("没找到日志文件：{}".format(args.dir))
        return 1

    for path in files:
        name = os.path.basename(path)
        d_rows, e_rows, j_rows = parse_file(path)
        stem = os.path.splitext(name)[0]
        if d_rows:
            write_csv(os.path.join(args.out, stem + "_snapshot.csv"), D_COLS, d_rows)
        if e_rows:
            write_csv(os.path.join(args.out, stem + "_events.csv"),
                      ["ts_ms", "ev", "value_milli", "level"], e_rows)
        md = summarize(name, d_rows, e_rows, j_rows)
        with open(os.path.join(args.out, stem + "_摘要.md"), "w", encoding="utf-8") as fh:
            fh.write(md)
        print("{}: D={} E={} J={} -> {}".format(name, len(d_rows), len(e_rows), len(j_rows), args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
