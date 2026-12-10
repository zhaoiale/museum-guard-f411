# -*- coding: utf-8 -*-
"""假板子：按固件的 JSON 格式往 broker 推遥测和报警，并响应网页下发的指令。

没接 ESP-01S 的时候，用它把「真 MQTT 链路」跑通。字段与 app_net.c 的
App_Net_PublishTelem / PublishAlarm / PublishMode 完全一致。
"""

import argparse
import json
import math
import sys
import time

from mqtt_mini import Client

HOLD_S = 120.0          # 与固件 ALARM_HOLD_MS 一致

# 第 n 个周期做什么（周期默认 5s，想快就 --period 2）
SCRIPT = {
    3: ("bump", 0.118, 0.031, 1, 2),
    4: ("bump", 0.097, 0.028, None, None),
    5: ("bump", 0.071, 0.024, None, None),
    7: ("event", 6, 1.0, "door"),
    9: ("event", 5, 1.0, "pir"),
    13: ("bump", 0.104, 0.053, 2, 2),
    15: ("event", 3, 5.0, "j3"),
    21: ("bump", 0.123, 0.060, 1, 2),
}


def telem(temp, rh, pk, dc, n, mode, alarm, logs):
    return json.dumps({
        "t": round(temp, 1), "rh": round(rh, 1),
        "pk": round(pk, 3), "dc": round(dc, 3),
        "n": n, "mode": mode, "alarm": 1 if alarm else 0, "log": logs
    }, separators=(",", ":"))


def alarm(ev, value, level):
    return json.dumps({"ev": ev, "v": round(value, 3), "lv": level},
                      separators=(",", ":"))


def main():
    ap = argparse.ArgumentParser(description="假板子：模拟固件往 broker 推数据")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--prefix", default="museum001", help="与固件 MQTT_CLIENT_ID 一致")
    ap.add_argument("--period", type=float, default=5.0, help="遥测周期，真机是 30s")
    ap.add_argument("--loop", action="store_true", help="脚本跑完从头再来")
    args = ap.parse_args()

    c = Client(args.host, args.port, args.prefix)
    try:
        c.connect(will=(args.prefix + "/status", "offline", 1, True))
    except OSError as e:
        print("连不上 broker %s:%d -> %s" % (args.host, args.port, e), flush=True)
        return 1
    c.subscribe([(args.prefix + "/cmd", 0)])

    mode = "CLOSED"
    alarm_on = False
    alarm_since = 0.0
    logs = 0
    n_short = 0
    c.publish(args.prefix + "/status", json.dumps({"mode": mode}), qos=1, retain=True)
    print("假板子已连上 %s:%d，client=%s，周期 %.1fs" % (args.host, args.port, args.prefix, args.period), flush=True)

    tick = 0
    next_at = time.time()
    temp, rh, pk, dc = 14.0, 56.7, 0.006, 0.003

    try:
        while True:
            try:
                incoming = c.poll(0.2)
            except (ConnectionError, OSError) as e:
                print("broker 断开（%s），假板子退出" % e, flush=True)
                return 2

            for topic, payload in incoming:
                if topic.endswith("/cmd"):
                    cmd = payload.strip()
                    print("  <- cmd %s" % cmd, flush=True)
                    c.publish(args.prefix + "/alarm", alarm(7, 1.0, 0), qos=0)
                    if '"open"' in cmd or '"toggle"' in cmd:
                        mode = "OPEN" if ('"open"' in cmd or mode == "CLOSED") else "CLOSED"
                        c.publish(args.prefix + "/status", json.dumps({"mode": mode}), qos=1, retain=True)
                    elif '"closed"' in cmd:
                        mode = "CLOSED"
                        c.publish(args.prefix + "/status", json.dumps({"mode": mode}), qos=1, retain=True)
                    elif '"mute"' in cmd:
                        alarm_on = False
                        print("  -- 静音", flush=True)

            if time.time() >= next_at:
                tick += 1
                next_at += args.period
                pk = 0.004 + (tick * 37 % 7) * 0.0009
                dc = 0.002 + (tick * 13 % 5) * 0.0006
                temp = 14.0 + 0.34 * math.sin(tick / 8.0)
                rh = 56.7 + 1.9 * math.sin(tick / 11.0 + 1.2)

                step = SCRIPT.get(tick)
                if step and step[0] == "bump":
                    _, pk, dc, ev, lv = step
                    if ev:
                        lvl = lv if mode == "CLOSED" else 1
                        c.publish(args.prefix + "/alarm", alarm(ev, pk, lvl), qos=1)
                        logs += 1 if lvl >= 2 else 0
                        if lvl >= 2:
                            alarm_on, alarm_since = True, time.time()
                        print("  !! 事件 %d 值 %.3f 等级 %d（事件 %d）" % (ev, pk, lvl, tick), flush=True)
                    else:
                        n_short += 1
                elif step and step[0] == "event":
                    _, ev, val, kind = step
                    lvl = 2 if mode == "CLOSED" else 1
                    c.publish(args.prefix + "/alarm", alarm(ev, val, lvl), qos=1)
                    if lvl >= 2:
                        alarm_on, alarm_since = True, time.time()
                        logs += 1
                    print("  !! 事件 %s 等级 %d" % (kind, lvl), flush=True)

                if alarm_on and time.time() - alarm_since >= HOLD_S:
                    alarm_on = False
                    print("  -- 报警保持 %ds 到点，自动复位" % HOLD_S, flush=True)

                c.publish(args.prefix + "/telem",
                          telem(temp, rh, pk, dc, n_short % 6, mode, alarm_on, logs), qos=0)
                n_short = 0 if tick % 4 == 0 else n_short

                if args.loop and tick >= 24:
                    tick = 0
    except KeyboardInterrupt:
        c.close()
        print("假板子退出", flush=True)
    return 0


if __name__ == "__main__":
    if sys.stdout.encoding and sys.stdout.encoding.lower() != "utf-8":
        try:
            sys.stdout.reconfigure(encoding="utf-8")
        except Exception:
            pass
    sys.exit(main())
