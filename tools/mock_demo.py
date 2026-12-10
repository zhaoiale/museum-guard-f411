# -*- coding: utf-8 -*-
"""一条命令拉起整套演示：broker + 假板子。

    python tools\\mock_demo.py

然后网页「连接设置」里填 ws://127.0.0.1:8083/mqtt（手机/别的机器用本机局域网 IP）。
接了真板子就把假板子关掉，只留 broker：python tools\\mock_broker.py
"""

import argparse
import os
import subprocess
import sys
import time

from mock_broker import Server, log

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser(description="一键演示：broker + 假板子")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--ws-port", type=int, default=8083)
    ap.add_argument("--period", type=float, default=5.0)
    ap.add_argument("--prefix", default="museum001")
    ap.add_argument("--no-board", action="store_true", help="只起 broker，不放假板子")
    args = ap.parse_args()

    srv = Server("0.0.0.0", args.port, args.ws_port).start()
    log("broker 就绪：TCP %d / WebSocket %d" % (args.port, args.ws_port))

    child = None
    if not args.no_board:
        cmd = [sys.executable, os.path.join(HERE, "mock_board.py"),
               "--host", "127.0.0.1", "--port", str(args.port),
               "--prefix", args.prefix, "--period", str(args.period), "--loop"]
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        child = subprocess.Popen(cmd, env=env)

    log("网页里填：ws://127.0.0.1:%d/mqtt" % args.ws_port)
    log("局域网里其它设备填：ws://<本机IP>:%d/mqtt" % args.ws_port)
    log("Ctrl+C 全部退出")

    try:
        while True:
            if child is not None and child.poll() is not None:
                log("假板子已退出（code=%s），broker 仍在运行" % child.returncode)
                child = None
            time.sleep(1)
    except KeyboardInterrupt:
        pass
    finally:
        if child is not None:
            child.terminate()
            try:
                child.wait(5)
            except subprocess.TimeoutExpired:
                child.kill()
        srv.stop()
        log("已全部停止")
    return 0


if __name__ == "__main__":
    if sys.stdout.encoding and sys.stdout.encoding.lower() != "utf-8":
        try:
            sys.stdout.reconfigure(encoding="utf-8")
        except Exception:
            pass
    sys.exit(main())
