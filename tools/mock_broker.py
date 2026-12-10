# -*- coding: utf-8 -*-
"""演示用极简 MQTT broker：TCP 1883（给板子）+ WebSocket 8083（给网页）。

刻意做的简化：无认证、无会话持久化、不重传、内存态。够答辩演示，正式用请换 EMQX/mosquitto。
一条命令起服务，网页连 ws://<本机IP>:8083/mqtt，板子连 <本机IP>:1883。
"""

import argparse
import base64
import hashlib
import socket
import struct
import sys
import threading
import time

from mqtt_mini import parse_publish, publish_packet, read_varint, topic_match

GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
PRINT_LOCK = threading.Lock()


def log(msg):
    with PRINT_LOCK:
        print("%s %s" % (time.strftime("%H:%M:%S"), msg), flush=True)


# --------------------------------------------------------------------------- 传输层
class TCPConn(object):
    def __init__(self, sock):
        self.sock = sock

    def read_some(self):
        return self.sock.recv(4096)

    def send(self, data):
        self.sock.sendall(data)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class WSConn(object):
    """把 WebSocket 帧拆成字节流，上层当普通 socket 用。"""

    def __init__(self, sock):
        self.sock = sock
        self.raw = b""

    def handshake(self):
        self.sock.settimeout(10)
        hdr = b""
        while b"\r\n\r\n" not in hdr:
            chunk = self.sock.recv(4096)
            if not chunk:
                return False
            hdr += chunk
            if len(hdr) > 16384:
                return False
        head, _, rest = hdr.partition(b"\r\n\r\n")
        text = head.decode("latin1")
        if "upgrade" not in text.lower():
            return False
        key = ""
        for line in text.split("\r\n"):
            if line.lower().startswith("sec-websocket-key:"):
                key = line.split(":", 1)[1].strip()
        if not key:
            return False
        accept = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
        resp = ("HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Accept: %s\r\n"
                "Sec-WebSocket-Protocol: mqtt\r\n\r\n" % accept)
        self.sock.sendall(resp.encode("latin1"))
        self.raw = rest
        self.sock.settimeout(None)
        return True

    def _need(self, n):
        while len(self.raw) < n:
            chunk = self.sock.recv(4096)
            if not chunk:
                return False
            self.raw += chunk
        return True

    def _frame(self, opcode, data):
        n = len(data)
        head = bytes([0x80 | opcode])
        if n < 126:
            head += bytes([n])
        elif n < 65536:
            head += bytes([126]) + struct.pack("!H", n)
        else:
            head += bytes([127]) + struct.pack("!Q", n)
        return head + data

    def read_some(self):
        while True:
            if not self._need(2):
                return b""
            b1, b2 = self.raw[0], self.raw[1]
            opcode = b1 & 0x0F
            masked = bool(b2 & 0x80)
            length = b2 & 0x7F
            pos = 2
            if length == 126:
                if not self._need(4):
                    return b""
                length = struct.unpack("!H", self.raw[2:4])[0]
                pos = 4
            elif length == 127:
                if not self._need(10):
                    return b""
                length = struct.unpack("!Q", self.raw[2:10])[0]
                pos = 10
            key = b""
            if masked:
                if not self._need(pos + 4):
                    return b""
                key = self.raw[pos:pos + 4]
                pos += 4
            if not self._need(pos + length):
                return b""
            data = self.raw[pos:pos + length]
            self.raw = self.raw[pos + length:]
            if masked and data:
                data = bytes(x ^ key[i & 3] for i, x in enumerate(data))
            if opcode == 0x8:
                return b""
            if opcode == 0x9:
                self.sock.sendall(self._frame(0xA, data))
                continue
            if opcode == 0xA:
                continue
            return data

    def send(self, data):
        self.sock.sendall(self._frame(0x2, data))

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


# --------------------------------------------------------------------------- 路由
class Broker(object):
    def __init__(self):
        self.lock = threading.Lock()
        self.sessions = []
        self.retained = {}
        self.telem = 0

    def add(self, session):
        with self.lock:
            self.sessions = [s for s in self.sessions if s.client_id != session.client_id]
            self.sessions.append(session)
            n = len(self.sessions)
        log("[+] %s 接入（当前 %d 个客户端）" % (session.client_id, n))

    def remove(self, session):
        with self.lock:
            if session in self.sessions:
                self.sessions.remove(session)
                n = len(self.sessions)
            else:
                n = len(self.sessions)
        if session.client_id:
            log("[-] %s 断开（当前 %d 个客户端）" % (session.client_id, n))

    def publish(self, topic, payload, qos=0, retain=False, origin=None):
        if retain:
            with self.lock:
                if payload:
                    self.retained[topic] = (payload, qos)
                else:
                    self.retained.pop(topic, None)
        with self.lock:
            targets = list(self.sessions)
        for s in targets:
            if s is origin:
                continue
            q = s.qos_for(topic)
            if q is None:
                continue
            s.send_publish(topic, payload, min(qos, q))

        if topic.endswith("/telem"):
            with self.lock:
                self.telem += 1
                n = self.telem
            if n % 6 == 1:
                log("  tele %s #%d" % (payload, n))
        elif not topic.endswith("/status"):
            log("  pub  %s  <-  %s" % (topic, payload))


# --------------------------------------------------------------------------- 会话
class Session(threading.Thread):
    def __init__(self, conn, broker):
        threading.Thread.__init__(self, daemon=True)
        self.conn = conn
        self.broker = broker
        self.buf = bytearray()
        self.client_id = None
        self.subs = []
        self.will = None
        self.graceful = False
        self.alive = True
        self.pid = 0
        self.send_lock = threading.Lock()

    # --- 对外
    def qos_for(self, topic):
        best = None
        for filt, q in self.subs:
            if topic_match(filt, topic):
                best = q if best is None else max(best, q)
        return best

    def send_publish(self, topic, payload, qos=0, retain=False):
        self.pid = (self.pid % 65535) + 1
        pkt = publish_packet(topic, payload, qos, retain, self.pid)
        try:
            with self.send_lock:
                self.conn.send(pkt)
        except OSError:
            pass

    # --- 线程主体
    def run(self):
        try:
            self._loop()
        except (OSError, ConnectionError, struct.error, IndexError):
            pass
        finally:
            self.broker.remove(self)
            if not self.graceful and self.will:
                topic, msg, qos, retain = self.will
                log("  [will] %s -> %s" % (topic, msg))
                self.broker.publish(topic, msg, qos, retain, origin=None)
            self.conn.close()

    def _loop(self):
        while self.alive:
            while len(self.buf) >= 2:
                length, pos = read_varint(self.buf, 1)
                if length is None or len(self.buf) < pos + length:
                    break
                head = self.buf[0]
                body = bytes(self.buf[pos:pos + length])
                del self.buf[:pos + length]
                self._dispatch(head, body)
            data = self.conn.read_some()
            if not data:
                return
            self.buf += data

    def _dispatch(self, head, body):
        kind = head >> 4
        if kind == 1:
            self._on_connect(body)
        elif kind == 3:
            topic, payload, qos, pid = parse_publish(head, body)
            if qos == 1:
                self.conn.send(bytes([0x40, 0x02, pid >> 8, pid & 0xFF]))
            self.broker.publish(topic, payload.decode("utf-8", "replace"), qos,
                                bool(head & 0x01), origin=None)
        elif kind == 8:
            self._on_subscribe(body)
        elif kind == 12:
            self.conn.send(b"\xd0\x00")
        elif kind == 14:
            self.graceful = True
            self.alive = False

    def _on_connect(self, body):
        pos = 0
        pl = struct.unpack("!H", body[pos:pos + 2])[0]
        pos += 2 + pl
        pos += 1                                   # level
        flags = body[pos]
        pos += 1
        pos += 2                                   # keepalive
        pl = struct.unpack("!H", body[pos:pos + 2])[0]
        pos += 2
        self.client_id = body[pos:pos + pl].decode("utf-8", "replace")
        pos += pl
        if flags & 0x04:
            tl = struct.unpack("!H", body[pos:pos + 2])[0]
            pos += 2
            wt = body[pos:pos + tl].decode("utf-8", "replace")
            pos += tl
            ml = struct.unpack("!H", body[pos:pos + 2])[0]
            pos += 2
            wm = body[pos:pos + ml].decode("utf-8", "replace")
            self.will = (wt, wm, (flags >> 3) & 3, bool(flags & 0x20))
        self.broker.add(self)
        self.conn.send(bytes([0x20, 0x02, 0x00, 0x00]))

    def _on_subscribe(self, body):
        pid = struct.unpack("!H", body[:2])[0]
        pos = 2
        granted = []
        while pos + 2 <= len(body):
            tl = struct.unpack("!H", body[pos:pos + 2])[0]
            pos += 2
            filt = body[pos:pos + tl].decode("utf-8", "replace")
            pos += tl
            qos = body[pos] if pos < len(body) else 0
            pos += 1
            self.subs.append((filt, min(qos, 1)))
            granted.append(min(qos, 1))
        log("[~] %s 订阅 %s" % (self.client_id, ", ".join(f for f, _ in self.subs)))
        resp = struct.pack("!H", pid) + bytes(granted)
        self.conn.send(bytes([0x90]) + bytes([len(resp)]) + resp)

        with self.broker.lock:
            retained = list(self.broker.retained.items())
        for topic, (payload, qos) in retained:
            if self.qos_for(topic) is not None:
                self.send_publish(topic, payload, min(qos, self.qos_for(topic)), True)


# --------------------------------------------------------------------------- 服务
class Server(object):
    def __init__(self, host="0.0.0.0", port=1883, ws_port=8083):
        self.broker = Broker()
        self.tcp = self._listen(host, port)
        self.port = port
        self.ws = self._listen(host, ws_port) if ws_port else None
        self.ws_port = ws_port
        self.running = False

    @staticmethod
    def _listen(host, port):
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            s.bind((host, port))
        except OSError as e:
            s.close()
            raise SystemExit("端口 %d 绑不上：%s\n换个端口：--port %d"
                             % (port, e.strerror, port + 1))
        s.listen(16)
        return s

    def start(self):
        self.running = True
        threading.Thread(target=self._accept_tcp, daemon=True).start()
        if self.ws:
            threading.Thread(target=self._accept_ws, daemon=True).start()
        return self

    def _accept_tcp(self):
        while self.running:
            try:
                sock, _ = self.tcp.accept()
            except OSError:
                return
            Session(TCPConn(sock), self.broker).start()

    def _accept_ws(self):
        while self.running:
            try:
                sock, _ = self.ws.accept()
            except OSError:
                return
            threading.Thread(target=self._ws_session, args=(sock,), daemon=True).start()

    def _ws_session(self, sock):
        conn = WSConn(sock)
        if not conn.handshake():
            conn.close()
            return
        Session(conn, self.broker).start()

    def stop(self):
        self.running = False
        for s in (self.tcp, self.ws):
            if s:
                try:
                    s.close()
                except OSError:
                    pass


def main():
    ap = argparse.ArgumentParser(description="演示用极简 MQTT broker（TCP + WebSocket）")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=1883, help="TCP 端口，给板子/ESP-01S 用")
    ap.add_argument("--ws-port", type=int, default=8083, help="WebSocket 端口，给网页用；填 0 关闭")
    args = ap.parse_args()

    srv = Server(args.host, args.port, args.ws_port)
    srv.start()
    log("broker 已启动")
    log("  板子        -> %s:%d" % ("<本机IP>", srv.port))
    log("  网页        -> ws://<本机IP>:%d/mqtt" % srv.ws_port)
    log("  本机测试用  -> ws://127.0.0.1:%d/mqtt" % srv.ws_port)
    log("Ctrl+C 结束")
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        log("正在关闭")
        srv.stop()


if __name__ == "__main__":
    if sys.stdout.encoding and sys.stdout.encoding.lower() != "utf-8":
        try:
            sys.stdout.reconfigure(encoding="utf-8")
        except Exception:
            pass
    main()
