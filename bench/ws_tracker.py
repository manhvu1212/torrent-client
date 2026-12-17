"""A minimal WebTorrent tracker (WebSocket), for tests. Also serves webpeer.html, a small peer that runs in a browser.

  python bench/ws_tracker.py <address> <port>
"""
import base64
import hashlib
import json
import pathlib
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

swarms: dict[str, dict[str, "Handler"]] = {}  # info-hash -> peer id -> its connection
lock = threading.Lock()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_GET(self):
        if self.headers.get("Upgrade", "").lower() != "websocket":
            body = pathlib.Path(__file__).with_name("webpeer.html").read_bytes() if self.path.split("?")[0] == "/" else b"ok"
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        key = hashlib.sha1((self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()
        self.send_response(101)
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", base64.b64encode(key).decode())
        self.end_headers()
        self.wlock = threading.Lock()
        try:
            while (message := self.receive()) is not None:
                self.announce(json.loads(message))
        except OSError:
            pass
        finally:
            self.close_connection = True
            with lock:
                for s in swarms.values():
                    for pid in [p for p, h in s.items() if h is self]:
                        del s[pid]

    def receive(self):
        data = b""
        while True:
            head = self.rfile.read(2)
            if len(head) < 2 or head[0] & 15 == 8:
                return None
            size = head[1] & 127
            if size == 126:
                size = struct.unpack("!H", self.rfile.read(2))[0]
            elif size == 127:
                size = struct.unpack("!Q", self.rfile.read(8))[0]
            mask = self.rfile.read(4)
            part = bytes(b ^ mask[i % 4] for i, b in enumerate(self.rfile.read(size)))
            if head[0] & 15 == 9:
                self.send(part, 10)
            elif head[0] & 15 in (0, 1, 2):
                data += part
                if head[0] & 0x80:
                    return data

    def send(self, data: bytes, opcode=1):
        n = len(data)
        head = bytes([0x80 | opcode]) + (bytes([n]) if n < 126 else b"\x7e" + struct.pack("!H", n) if n < 65536 else b"\x7f" + struct.pack("!Q", n))
        with self.wlock:
            self.wfile.write(head + data)

    def announce(self, m):
        ih, pid = m["info_hash"], m["peer_id"]
        with lock:
            swarm = swarms.setdefault(ih, {})
            if "answer" in m:
                target = swarm.get(m["to_peer_id"])
                if target:
                    target.send(json.dumps({"action": "announce", "info_hash": ih, "peer_id": pid, "offer_id": m["offer_id"], "answer": m["answer"]}).encode())
                return
            if m.get("event") == "stopped":
                swarm.pop(pid, None)
                return
            swarm[pid] = self
            others = [h for p, h in swarm.items() if p != pid]
        self.send(json.dumps({"action": "announce", "info_hash": ih, "interval": 5, "complete": 0, "incomplete": len(others) + 1}).encode())
        for offer, other in zip(m.get("offers", []), others):
            other.send(json.dumps({"action": "announce", "info_hash": ih, "peer_id": pid, "offer_id": offer["offer_id"], "offer": offer["offer"]}).encode())


if __name__ == "__main__":
    ThreadingHTTPServer((sys.argv[1], int(sys.argv[2])), Handler).serve_forever()
