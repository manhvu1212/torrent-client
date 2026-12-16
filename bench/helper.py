"""Runs inside the bench network: a minimal HTTP tracker plus a cgroup sampler.

/announce            BitTorrent HTTP tracker (compact, IPv4)
/count?hash=HEX      number of peers known for an info-hash
/seeders?hash=HEX    how many of those have the whole torrent
/reset               forget all peers
/start?cid=ID        start sampling that container's cgroup
/stop                stop sampling, return {cpu_s, anon_peak_mb, samples}

The container needs --cgroupns=host and /sys/fs/cgroup mounted read-only at /cg.
"""
import glob
import json
import socket
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote_to_bytes, urlsplit

peers: dict[bytes, dict[tuple[str, int], bool]] = {}  # info-hash -> peer -> is it a seeder
lock = threading.Lock()


class Sampler:
    def __init__(self, cid: str):
        self.cid, self.path = cid, None
        self.cpu0 = self.cpu1 = 0
        self.anon_peak = self.samples = 0
        self.stop = threading.Event()
        if self._find():
            self.cpu0 = self.cpu1 = self._cpu()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _find(self) -> bool:
        if not self.path:
            hits = glob.glob(f"/cg/**/*{self.cid}*/cpu.stat", recursive=True)
            self.path = hits[0].rsplit("/", 1)[0] if hits else None
        return bool(self.path)

    def _cpu(self) -> int:
        with open(self.path + "/cpu.stat") as f:
            return int(f.readline().split()[1])  # usage_usec

    def _sample(self):
        try:
            if not self._find():
                return
            self.cpu1 = self._cpu()
            with open(self.path + "/memory.stat") as f:
                anon = int(f.readline().split()[1])  # first line is "anon"
            self.anon_peak = max(self.anon_peak, anon)
            self.samples += 1
        except OSError:
            pass  # the container is starting or already gone

    def _run(self):
        while not self.stop.wait(0.1):
            self._sample()

    def finish(self) -> dict:
        self.stop.set()
        self.thread.join()
        self._sample()
        return {"cpu_s": round((self.cpu1 - self.cpu0) / 1e6, 3),
                "anon_peak_mb": round(self.anon_peak / 2**20, 1), "samples": self.samples}


sampler: Sampler | None = None


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def reply(self, body: bytes, code: int = 200):
        try:
            self.send_response(code)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except ConnectionError:
            self.close_connection = True  # clients do not wait for the answer to event=stopped

    def do_GET(self):
        global sampler
        url = urlsplit(self.path)
        q = {k: v[0] for k, v in parse_qs(url.query, encoding="latin-1").items()}
        if url.path == "/announce":
            return self.announce(url.query, q)
        if url.path == "/count":
            with lock:
                return self.reply(str(len(peers.get(bytes.fromhex(q["hash"]), {}))).encode())
        if url.path == "/seeders":
            with lock:
                return self.reply(str(sum(peers.get(bytes.fromhex(q["hash"]), {}).values())).encode())
        if url.path == "/reset":
            with lock:
                peers.clear()
            return self.reply(b"ok")
        if url.path == "/start":
            sampler = Sampler(q["cid"])
            return self.reply(b"ok")
        if url.path == "/stop" and sampler:
            return self.reply(json.dumps(sampler.finish()).encode())
        self.reply(b"not found", 404)

    def announce(self, raw: str, q: dict):
        # info_hash is binary, so take it from the raw query.
        ih = next(unquote_to_bytes(p[10:]) for p in raw.split("&") if p.startswith("info_hash="))
        me = (self.client_address[0], int(q["port"]))
        with lock:
            swarm = peers.setdefault(ih, {})
            if q.get("event") == "stopped":
                swarm.pop(me, None)
            else:
                swarm[me] = q.get("left") == "0"
            # Only seeders are handed out, so downloaders never serve each other.
            others = [p for p, is_seeder in swarm.items() if p != me and (is_seeder or (meet and swarm.get(me)))]
        compact = b"".join(socket.inet_aton(ip) + struct.pack("!H", port) for ip, port in others)
        self.reply(b"d8:intervali%de12:min intervali%de5:peers%d:%be" % (5 if meet else 30, 5, len(compact), compact))


# "meet": seeders also learn about downloaders and connect to them, for clients that are slow to connect out.
meet = len(sys.argv) > 3 and sys.argv[3] == "meet"
host, port = (sys.argv[1], int(sys.argv[2])) if len(sys.argv) > 2 else ("0.0.0.0", 8000)
ThreadingHTTPServer((host, port), Handler).serve_forever()
