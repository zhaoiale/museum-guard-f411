# -*- coding: utf-8 -*-
"""极简 MQTT 3.1.1 报文编解码 + 阻塞式客户端，不依赖第三方库。

只覆盖本项目实际用到的报文：CONNECT / CONNACK / PUBLISH / PUBACK / SUBSCRIBE /
SUBACK / PINGREQ / PINGRESP。不做重传、不做会话持久化——固件那边也是同样口径。
"""

import select
import socket
import struct


def varint(n):
    out = bytearray()
    while True:
        d = n % 128
        n //= 128
        if n:
            d |= 0x80
        out.append(d)
        if not n:
            return bytes(out)


def read_varint(buf, pos):
    mult, val = 1, 0
    while pos < len(buf):
        b = buf[pos]
        pos += 1
        val += (b & 0x7F) * mult
        if not b & 0x80:
            return val, pos
        mult *= 128
    return None, pos


def text(s):
    b = s.encode("utf-8")
    return struct.pack("!H", len(b)) + b


def packet(head, body):
    return bytes([head]) + varint(len(body)) + body


def connect_packet(client_id, keepalive=60, will=None):
    flags = 0x02                      # clean session
    payload = text(client_id)
    if will:
        topic, msg, qos, retain = will
        flags |= 0x04 | (qos << 3) | (0x20 if retain else 0)
        payload += text(topic) + text(msg)
    body = text("MQTT") + bytes([4, flags]) + struct.pack("!H", keepalive) + payload
    return packet(0x10, body)


def publish_packet(topic, payload, qos=0, retain=False, pid=0):
    body = text(topic)
    if qos > 0:
        body += struct.pack("!H", pid)
    body += payload.encode("utf-8") if isinstance(payload, str) else payload
    return packet(0x30 | (qos << 1) | (1 if retain else 0), body)


def subscribe_packet(pid, topics):
    body = struct.pack("!H", pid)
    for t, q in topics:
        body += text(t) + bytes([q])
    return packet(0x82, body)


def parse_publish(head, body):
    qos = (head >> 1) & 3
    tl = struct.unpack("!H", body[:2])[0]
    topic = body[2:2 + tl].decode("utf-8", "replace")
    off = 2 + tl
    pid = 0
    if qos:
        pid = struct.unpack("!H", body[off:off + 2])[0]
        off += 2
    return topic, body[off:], qos, pid


def topic_match(filt, topic):
    """支持 + 和 # 的通配匹配，够用就行。"""
    if filt == topic:
        return True
    f, t = filt.split("/"), topic.split("/")
    for i, part in enumerate(f):
        if part == "#":
            return True
        if i >= len(t):
            return False
        if part != "+" and part != t[i]:
            return False
    return len(f) == len(t)


class Client(object):
    """阻塞式最小客户端：connect / subscribe / publish / poll。"""

    def __init__(self, host="127.0.0.1", port=1883, client_id="mini", keepalive=60):
        self.host = host
        self.port = port
        self.client_id = client_id
        self.keepalive = keepalive
        self.sock = None
        self.buf = bytearray()
        self.pid = 0
        self.on_message = None

    def connect(self, will=None, timeout=10):
        self.sock = socket.create_connection((self.host, self.port), timeout)
        self.sock.settimeout(timeout)
        self.sock.sendall(connect_packet(self.client_id, self.keepalive, will))
        head, body = self._read_packet(timeout)
        if head >> 4 != 2:
            raise RuntimeError("不是 CONNACK，收到 type=%d" % (head >> 4))
        if body[1] != 0:
            raise RuntimeError("broker 拒绝连接，返回码 %d" % body[1])
        return self

    def subscribe(self, topics):
        """topics: [(filter, qos)]"""
        self.pid += 1
        self.sock.sendall(subscribe_packet(self.pid, topics))
        return self.pid

    def publish(self, topic, payload, qos=0, retain=False):
        if qos > 0:
            self.pid += 1
        self.sock.sendall(publish_packet(topic, payload, qos, retain, self.pid))

    def poll(self, timeout=0.2):
        """收一轮报文，返回 [(topic, payload_text)]；期间顺带回 PUBACK。"""
        got = []
        for _ in range(32):
            head, body = self._read_packet(timeout, optional=True)
            if head is None:
                break
            kind = head >> 4
            if kind == 3:
                topic, payload, qos, pid = parse_publish(head, body)
                if qos == 1:
                    self.sock.sendall(bytes([0x40, 0x02, pid >> 8, pid & 0xFF]))
                got.append((topic, payload.decode("utf-8", "replace")))
            elif kind == 6:                      # PUBREL，忽略
                continue
            timeout = 0.01
        return got

    def ping(self):
        self.sock.sendall(b"\xc0\x00")

    def close(self, graceful=True):
        if not self.sock:
            return
        try:
            if graceful:
                self.sock.sendall(b"\xe0\x00")
        except OSError:
            pass
        try:
            self.sock.close()
        finally:
            self.sock = None

    def _read_packet(self, timeout, optional=False):
        deadline = None if timeout is None else __import__("time").time() + timeout
        while True:
            if len(self.buf) >= 2:
                length, pos = read_varint(self.buf, 1)
                if length is not None and len(self.buf) >= pos + length:
                    head = self.buf[0]
                    body = bytes(self.buf[pos:pos + length])
                    del self.buf[:pos + length]
                    return head, body
            remain = None
            if deadline is not None:
                remain = deadline - __import__("time").time()
                if remain <= 0:
                    if optional:
                        return None, None
                    raise socket.timeout("等 MQTT 报文超时")
            r, _, _ = select.select([self.sock], [], [], remain)
            if not r:
                if optional:
                    return None, None
                raise socket.timeout("等 MQTT 报文超时")
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("broker 断开连接")
            self.buf += chunk
