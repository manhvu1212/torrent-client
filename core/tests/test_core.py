"""Integration tests of torrent-core on a closed swarm on 127.0.0.1. Standard library only.

  python core/tests/test_core.py <torrent-core> <tc> [unittest arguments]

tc (from spike/) creates the torrents and seeds them; bench/helper.py is the tracker.
"""
import base64
import hashlib
import http.client
import json
import os
import pathlib
import shutil
import socket
import sqlite3
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CORE, TC = (str(pathlib.Path(p).resolve()) for p in sys.argv[1:3])
HELPER = pathlib.Path(__file__).resolve().parents[2] / "bench" / "helper.py"
MB = 2**20
SETTINGS = {"listen_address": "127.0.0.1", "dht": False, "lsd": False, "port_forwarding": False}


def free_port() -> int:
    """A port that is free for TCP and UDP; Windows reserves ranges of either."""
    while True:
        with socket.socket() as s, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
            s.bind(("127.0.0.1", 0))
            try:
                u.bind(s.getsockname())
            except OSError:
                continue
            return s.getsockname()[1]


def accepts(port) -> bool:
    with socket.socket() as s:
        return s.connect_ex(("127.0.0.1", port)) == 0


def wait_for(what, predicate, timeout=30, step=0.05):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if value := predicate():
            return value
        time.sleep(step)
    raise AssertionError(f"timeout: {what}")


def sha256(path) -> str:
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


class Core:
    """One torrent-core process on its own data directory."""

    def __init__(self, data: pathlib.Path, settings=None, arguments=()):
        self.data, self.arguments = data, arguments
        data.mkdir(exist_ok=True)
        (data / "settings.json").write_text(json.dumps({**SETTINGS, "listen_port": free_port(), **(settings or {})}))
        self.proc = None
        self.start()

    def start(self):
        (self.data / "api.json").unlink(missing_ok=True)
        self.log = open(self.data / "core.log", "a")
        self.proc = subprocess.Popen([CORE, "--data-dir", str(self.data), "--listen", "127.0.0.1:0",
                                      "--settings", str(self.data / "settings.json"), *self.arguments], stderr=self.log)

        def ready():
            if self.proc.poll() is not None:
                raise AssertionError("core exited: " + (self.data / "core.log").read_text())
            return (self.data / "api.json").exists()
        wait_for("core start", ready)
        api = json.loads((self.data / "api.json").read_text())
        self.url, self.token = api["url"], api["token"]

    def call(self, method, path, body=None, token=None, headers=None):
        """Returns (status, parsed body)."""
        h = {"Authorization": f"Bearer {self.token if token is None else token}", **(headers or {})}
        data = body if isinstance(body, bytes) else None if body is None else json.dumps(body).encode()
        try:
            with urllib.request.urlopen(urllib.request.Request(self.url + "/api/v1" + path, data, h, method=method), timeout=30) as r:
                text = r.read()
                return r.status, json.loads(text) if text else None
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read())

    def ok(self, method, path, body=None):
        status, result = self.call(method, path, body)
        assert status < 300, (method, path, status, result)
        return result

    def stop(self):
        """Clean stop through the API."""
        if self.proc.poll() is None:
            self.ok("POST", "/shutdown")
            self.proc.wait(40)
        self.log.close()
        return self.proc.returncode

    def kill(self):
        self.proc.kill()
        self.proc.wait()
        self.log.close()


class WebSocket:
    """Just enough of RFC 6455 for the tests."""

    def __init__(self, core: Core, headers=""):
        host = core.url.removeprefix("http://")
        self.sock = socket.create_connection(host.split(":"), timeout=15)
        self.sock.sendall((f"GET /api/v1/events HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                           f"Sec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\nSec-WebSocket-Version: 13\r\n{headers}\r\n").encode())
        self.file = self.sock.makefile("rb")
        assert b" 101 " in self.file.readline()
        while self.file.readline() != b"\r\n":
            pass

    def send(self, text: str):
        data, mask = text.encode(), os.urandom(4)
        assert len(data) < 126
        self.sock.sendall(bytes([0x81, 0x80 | len(data)]) + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def receive(self):
        """The next JSON message, or None when the server closed the connection."""
        payload = b""
        while True:
            head = self.file.read(2)
            if len(head) < 2 or head[0] & 15 == 8:
                return None
            size = head[1] & 127
            if size == 126:
                size = struct.unpack("!H", self.file.read(2))[0]
            elif size == 127:
                size = struct.unpack("!Q", self.file.read(8))[0]
            data = self.file.read(size)
            if head[0] & 15 in (0, 1):
                payload += data
                if head[0] & 0x80:
                    return json.loads(payload)

    def close(self):
        self.file.close()
        self.sock.close()


class SwarmTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="tc-core-", ignore_cleanup_errors=True)
        cls.root = pathlib.Path(cls.tmp.name)
        port = free_port()
        cls.tracker_url = f"http://127.0.0.1:{port}"
        cls.tracker = subprocess.Popen([sys.executable, str(HELPER), "127.0.0.1", str(port)])

        def up():
            try:
                return urllib.request.urlopen(cls.tracker_url + "/reset", timeout=2).read() == b"ok"
            except OSError:
                return False
        wait_for("tracker", up)

        cls.src = cls.root / "src"
        (cls.src / "multi" / "thư mục").mkdir(parents=True)
        for name, mb in (("single.bin", 64), ("multi/a.bin", 8), ("multi/b.bin", 8), ("multi/thư mục/tiếng Việt.bin", 4)):
            with open(cls.src / name, "wb") as f:
                for _ in range(mb):
                    f.write(os.urandom(MB))
        cls.torrents, cls.seeders = {}, []
        for key, kind, path in (("v1", "v1", "single.bin"), ("v2", "v2", "single.bin"), ("hybrid", "hybrid", "single.bin"),
                                ("multi", "v1", "multi")):
            file = cls.root / f"{key}.torrent"
            made = json.loads(subprocess.run([TC, "make", kind, str(cls.src / path), str(file), cls.tracker_url + "/announce"],
                                             capture_output=True, check=True).stdout)
            cls.torrents[key] = {"torrent": base64.b64encode(file.read_bytes()).decode(), "magnet": made["magnet"]}

    def seed(self, key, up_kib=0):
        """Starts a seeder; it is stopped at the end of the test."""
        p = subprocess.Popen([TC, "seed", str(self.root / f"{key}.torrent"), str(self.src), "--bind", "127.0.0.1",
                              "--port", str(free_port()), "--up", str(up_kib)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.addCleanup(lambda: (p.kill(), p.wait(), p.stdout.close()))
        m = self.torrents[key]["magnet"]
        ih = m.split("urn:btih:")[1][:40] if "urn:btih:" in m else m.split("urn:btmh:1220")[1][:40]

        def announced():
            self.assertIsNone(p.poll(), "the seeder exited")
            return int(urllib.request.urlopen(f"{self.tracker_url}/count?hash={ih}", timeout=5).read()) > 0
        wait_for("seeder", announced)

    @classmethod
    def tearDownClass(cls):
        cls.tracker.kill()
        cls.tracker.wait()
        cls.tmp.cleanup()

    def reset_tracker(self):
        urllib.request.urlopen(self.tracker_url + "/reset", timeout=5).close()

    def setUp(self):
        self.reset_tracker()
        self.cores = []

    def tearDown(self):
        for c in self.cores:
            if c.proc.poll() is None:
                c.kill()

    def core(self, name=None, settings=None, arguments=()) -> Core:
        c = Core(self.root / f"core-{name or self.id().split('.')[-1]}", settings, arguments)
        self.cores.append(c)
        return c

    def wait_state(self, core, tid, *states, timeout=60):
        return wait_for(f"state {states}", lambda: (t := core.ok("GET", f"/torrents/{tid}"))["state"] in states and t, timeout)

    # ---- Watching while downloading ----

    def stream(self, core, path, headers=None, method="GET"):
        """Returns (status, headers, body)."""
        link = http.client.HTTPConnection(core.url.removeprefix("http://"), timeout=60)
        try:
            link.request(method, path, headers=headers or {})
            r = link.getresponse()
            return r.status, r.headers, r.read()
        finally:
            link.close()

    def test_stream_of_a_complete_torrent(self):
        c = self.core()
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "save_path": str(self.src)})["id"]
        self.wait_state(c, tid, "seeding")
        c.ok("PATCH", f"/torrents/{tid}", {"paused": True})
        for f in c.ok("GET", f"/torrents/{tid}/files"):
            with self.subTest(file=f["path"]):
                want = (self.src / f["path"]).read_bytes()
                play = c.ok("POST", f"/torrents/{tid}/files/{f['index']}/play")
                self.assertEqual((play["name"], play["size"]), (pathlib.PurePath(f["path"]).name, len(want)))
                status, headers, body = self.stream(c, play["path"])
                self.assertEqual((status, headers["Content-Length"], headers["Accept-Ranges"]), (200, str(len(want)), "bytes"))
                self.assertTrue(body == want)
                for ask, first, last in (("bytes=0-0", 0, 0), ("bytes=1000000-3000000", 1000000, 3000000), ("bytes=-7", len(want) - 7, len(want) - 1),
                                         ("bytes=4000000-", 4000000, len(want) - 1), ("bytes=5-99999999999", 5, len(want) - 1)):
                    status, headers, body = self.stream(c, play["path"], {"Range": ask})
                    self.assertEqual((status, headers["Content-Range"]), (206, f"bytes {first}-{last}/{len(want)}"), ask)
                    self.assertTrue(body == want[first:last + 1], ask)
        for ignored in ("bytes=5-2", "bytes=a-b", "bytes=0-1,3-4", "items=0-1", "bytes=--5", "bytes=-"):
            self.assertEqual(self.stream(c, play["path"], {"Range": ignored}, "HEAD")[0], 200, ignored)
        status, headers, body = self.stream(c, play["path"], {"Range": f"bytes={len(want)}-"})
        self.assertEqual((status, headers["Content-Range"], body), (416, f"bytes */{len(want)}", b""))
        etag = self.stream(c, play["path"], method="HEAD")[1]["ETag"]
        self.assertEqual(self.stream(c, play["path"], {"Range": "bytes=0-9", "If-Range": etag})[0], 206)
        self.assertEqual(self.stream(c, play["path"], {"Range": "bytes=0-9", "If-Range": '"other"'}, "HEAD")[0], 200)
        # The key opens only its own file, and no key opens anything else.
        _, key, torrent, index, name = play["path"].strip("/").split("/")
        for path in (f"/stream/{key}/{torrent}/0/x", f"/stream/{'0' * 64}/{torrent}/{index}/x", f"/stream/{key}/{torrent}/{index}",
                     f"/stream/{key}/99/{index}/x", "/stream/", f"/stream/{key}/{torrent}/99999999999/x"):
            self.assertEqual(self.stream(c, path)[0], 404, path)
        self.assertEqual(self.stream(c, play["path"], {"Host": "evil.example"})[0], 403)
        self.assertEqual(self.stream(c, play["path"], method="POST")[0], 405)
        self.assertEqual(c.call("POST", f"/torrents/{tid}/files/99/play")[0], 404)

    def test_stream_while_downloading(self):
        self.seed("v1", up_kib=8 * 1024)  # 64 MB would take 8 s
        c = self.core()
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "paused": True})["id"]
        play = c.ok("POST", f"/torrents/{tid}/files/0/play")  # also starts it
        want = (self.src / "single.bin").read_bytes()
        wait_for("first piece", lambda: c.ok("GET", f"/torrents/{tid}")["progress"] > 0)
        for first in (40 * MB + 12345, 10 * MB + 7):  # jump ahead, then back
            begin = time.monotonic()
            status, _, body = self.stream(c, play["path"], {"Range": f"bytes={first}-{first + 4 * MB}"})
            taken = time.monotonic() - begin
            self.assertEqual(status, 206)
            self.assertTrue(body == want[first:first + 4 * MB + 1])
            self.assertLess(taken, 4)
        self.assertLess(c.ok("GET", f"/torrents/{tid}")["progress"], 0.9)
        # A reader that leaves early, and one whose torrent is removed.
        host = c.url.removeprefix("http://")
        with socket.create_connection(host.split(":"), timeout=10) as s:
            s.sendall(f"GET {play['path']} HTTP/1.1\r\nHost: {host}\r\nRange: bytes={60 * MB}-\r\n\r\n".encode())
            self.assertIn(b" 206 ", s.recv(100))
        self.assertTrue(self.stream(c, play["path"])[2] == want)
        self.wait_state(c, tid, "seeding")
        self.assertEqual(sha256(c.data / "downloads/single.bin"), sha256(self.src / "single.bin"))

    def test_stream_ends_with_its_torrent(self):
        c = self.core()  # nobody has the data
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"]})["id"]
        path = c.ok("POST", f"/torrents/{tid}/files/0/play")["path"]
        host = c.url.removeprefix("http://")
        with socket.create_connection(host.split(":"), timeout=20) as s:
            s.sendall(f"GET {path} HTTP/1.1\r\nHost: {host}\r\n\r\n".encode())
            self.assertIn(b" 200 ", s.recv(4096))
            c.ok("DELETE", f"/torrents/{tid}")
            self.assertEqual(s.recv(4096), b"")
        # A reader must not hold up the stop either.
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"]})["id"]
        path = c.ok("POST", f"/torrents/{tid}/files/0/play")["path"]
        with socket.create_connection(host.split(":"), timeout=20) as s:
            s.sendall(f"GET {path} HTTP/1.1\r\nHost: {host}\r\n\r\n".encode())
            self.assertIn(b" 200 ", s.recv(4096))
            self.assertEqual(c.stop(), 0)

    # ---- Other ways in and out ----

    def webtorrent_pair(self, **settings):
        """A seeder and a downloader that know each other only through a WebSocket tracker."""
        port = free_port()
        tracker = subprocess.Popen([sys.executable, str(HELPER.with_name("ws_tracker.py")), "127.0.0.1", str(port)])
        self.addCleanup(lambda: (tracker.kill(), tracker.wait()))
        wait_for("ws tracker", lambda: accepts(port))
        common = {"listen_address": "", "pex": False, "stun_server": ""}
        a = self.core("ws-a-" + self.id().split(".")[-1], common)
        a.ok("POST", "/create", {"path": str(self.src / "multi"), "trackers": [f"ws://127.0.0.1:{port}/announce"], "seed": True})
        made = wait_for("creation", lambda: (c := a.ok("GET", "/create"))["state"] == "done" and c)
        time.sleep(1)
        b = self.core("ws-b-" + self.id().split(".")[-1], {**common, **settings})
        return b, b.ok("POST", "/torrents", {"torrent": made["torrent"]})["id"]

    def test_webtorrent(self):
        b, tid = self.webtorrent_pair()
        self.wait_state(b, tid, "seeding")
        for f in (self.src / "multi").rglob("*.bin"):
            self.assertEqual(sha256(f), sha256(b.data / "downloads" / f.relative_to(self.src)))

    def test_webtorrent_is_off_for_one_address(self):
        # WebRTC would tell peers the addresses of all adapters.
        b, tid = self.webtorrent_pair(listen_address="127.0.0.1")
        time.sleep(5)
        self.assertEqual((b.ok("GET", f"/torrents/{tid}")["done"], b.ok("GET", f"/torrents/{tid}/peers")), (0, []))

    def test_webhook(self):
        got, answers = [], [500, 200]

        class Receiver(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_POST(self):
                got.append((self.headers["Content-Type"], json.loads(self.rfile.read(int(self.headers["Content-Length"])))))
                self.send_response(answers[min(len(got), len(answers)) - 1])
                self.send_header("Content-Length", "0")
                self.end_headers()
        server = ThreadingHTTPServer(("127.0.0.1", 0), Receiver)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(lambda: (server.shutdown(), server.server_close()))
        self.seed("v1")
        c = self.core(settings={"webhook_url": f"http://127.0.0.1:{server.server_port}/x?key=secret"})
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"]})["id"]
        wait_for("second attempt", lambda: len(got) == 2)
        kind, message = got[1]
        self.assertEqual((kind, message["event"], message["name"], message["torrent"]["id"], message["torrent"]["state"]),
                         ("application/json", "finished", "single.bin", tid, "seeding"))
        time.sleep(1.5)
        self.assertEqual(len(got), 2)
        c.stop()
        self.assertNotIn("secret", (c.data / "core.log").read_text())

    def test_a_silent_server_does_not_delay_the_stop(self):
        silent = socket.create_server(("127.0.0.1", 0))  # accepts and never answers
        self.addCleanup(silent.close)
        url = f"http://127.0.0.1:{silent.getsockname()[1]}/"
        c = self.core()
        c.ok("POST", "/feeds", {"url": url})
        host = c.url.removeprefix("http://")
        with socket.create_connection(host.split(":")) as s:  # somebody adds a torrent by its address at the same time
            body = json.dumps({"url": url})
            s.sendall(f"POST /api/v1/inspect HTTP/1.1\r\nHost: {host}\r\nAuthorization: Bearer {c.token}\r\nContent-Length: {len(body)}\r\n\r\n{body}".encode())
            time.sleep(1)
            begin = time.monotonic()
            c.ok("POST", "/shutdown")
            c.proc.wait(90)
            c.log.close()
        self.assertEqual(c.proc.returncode, 0)
        self.assertLess(time.monotonic() - begin, 5)

    def test_network_interface(self):
        c = self.core(settings={"network_interface": "no such adapter", "listen_address": ""})
        self.assertEqual((c.ok("GET", "/status")["offline"], c.ok("GET", "/status")["listen_port"]), (True, 0))
        self.assertEqual(c.call("POST", "/inspect", {"url": self.tracker_url + "/reset"})[1]["error"]["code"], "offline")
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"]})["id"]
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["state"], "queued")
        self.assertEqual(c.call("PATCH", "/settings", {"proxy_type": "socks5"})[0], 400)
        up = [i for i in c.ok("GET", "/interfaces") if i["up"]]
        if not up:
            self.skipTest("no network adapter")
        c.ok("PATCH", "/settings", {"network_interface": up[0]["name"]})
        wait_for("listening", lambda: c.ok("GET", "/status")["listen_port"])
        self.assertFalse(c.ok("GET", "/status")["offline"])
        c.ok("PATCH", "/settings", {"network_interface": "gone"})
        wait_for("offline", lambda: c.ok("GET", "/status")["offline"])
        c.ok("PATCH", "/settings", {"network_interface": ""})
        wait_for("online", lambda: not c.ok("GET", "/status")["offline"])
        self.wait_state(c, tid, "downloading")

    def test_seed_limit_of_one_torrent(self):
        c = self.core(settings={"seed_time_limit": 0})
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "save_path": str(self.src)})["id"]
        self.wait_state(c, tid, "seeding")
        self.assertEqual(c.call("PATCH", f"/torrents/{tid}", {"seed_ratio_limit": -3})[0], 400)
        c.ok("PATCH", f"/torrents/{tid}", {"seed_ratio_limit": -1, "seed_time_limit": 10})
        c.stop()
        with sqlite3.connect(c.data / "core.db") as db:  # as if it had seeded for long
            resume = db.execute("SELECT resume FROM torrents").fetchone()[0]
            at = resume.index(b"13:finished_timei") + 17
            db.execute("UPDATE torrents SET resume = ?", (resume[:at] + b"700" + resume[resume.index(b"e", at):],))
        db.close()
        c.start()
        t = self.wait_state(c, tid, "paused")
        self.assertEqual((t["seed_ratio_limit"], t["seed_time_limit"]), (-1, 10))
        self.assertGreaterEqual(t["seeding_time"], 700)
        c.ok("PATCH", f"/torrents/{tid}", {"paused": False})
        time.sleep(2.5)
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["state"], "seeding")  # the user knows better

    def test_health_in_the_log(self):
        os.environ["TC_HEALTH_SECONDS"] = "1"
        try:
            c = self.core()
        finally:
            del os.environ["TC_HEALTH_SECONDS"]
        c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "paused": True})
        lines = lambda: [json.loads(x) for x in (c.data / "core.log").read_text().splitlines() if '"health"' in x]
        line = wait_for("health", lambda: (h := lines()) and h[-1]["torrents"] == 1 and h[-1])
        self.assertGreater(line["memory_mb"], 0)
        self.assertGreater(line["handles"], 5)
        self.assertGreater(line["threads"], 3)
        self.assertEqual((line["running"], line["readers"]), (0, 0))
        self.assertTrue({"cpu_s", "peers", "download_kib_s", "upload_kib_s", "dht_nodes", "disk_queue", "notices"} <= set(line))

    def test_names_that_are_not_text(self):
        """One link with such a name must not make the whole list unreadable, now or after a restart."""
        port = free_port()
        c = self.core(settings={"qbt_enabled": True, "qbt_port": port})
        name = "a%FF%C0%AFb%ED%A0%80%E2%82"  # a lone byte, a form that is too long, half a surrogate pair, a cut off sign
        good = "T%C3%AAn%20%F0%9F%8E%AC"
        for i, n in enumerate((name, good)):
            c.ok("POST", "/torrents", {"magnet": f"magnet:?xt=urn:btih:{i + 1:040}&dn={n}", "paused": True})
        want = ["a" + "\ufffd" * 3 + "b" + "\ufffd" * 5, "Tên \U0001f3ac"]
        for _ in range(2):
            self.assertEqual([t["name"] for t in c.ok("GET", "/torrents")], want)
            ws = WebSocket(c, f"Authorization: Bearer {c.token}\r\n")
            self.assertEqual([t["name"] for t in ws.receive()["torrents"]], want)
            ws.close()
            status, _, text = self.qbt(port, "auth/login", {"password": c.token})
            self.assertEqual(status, 200)
            sid = _["Set-Cookie"].split(";")[0]
            self.assertEqual([t["name"] for t in json.loads(self.qbt(port, "torrents/info", cookie=sid)[2])], want)
            self.qbt(port, "torrents/createCategory?x=1&category=%FF", {"a": "b"}, sid)
            self.assertEqual(self.qbt(port, "torrents/categories", cookie=sid)[0], 200)
            c.stop()
            c.start()

    # ---- The API of qBittorrent ----

    def qbt(self, port, path, form=None, cookie="", files=None, query=""):
        """Returns (status, headers, text), like a program that uses qBittorrent would see it."""
        headers, body = {"Cookie": cookie} if cookie else {}, None
        if files is not None:
            mark = "----x9"
            body = b"".join(f'--{mark}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode() for k, v in (form or {}).items())
            body += b"".join(f'--{mark}\r\nContent-Disposition: form-data; name="torrents"; filename="{n}"\r\nContent-Type: application/x-bittorrent\r\n\r\n'.encode()
                             + data + b"\r\n" for n, data in files.items()) + f"--{mark}--\r\n".encode()
            headers["Content-Type"] = f"multipart/form-data; boundary={mark}"
        elif form is not None:
            body = urllib.parse.urlencode(form).encode()
            headers["Content-Type"] = "application/x-www-form-urlencoded"
        link = http.client.HTTPConnection("127.0.0.1", port, timeout=30)
        try:
            link.request("GET" if body is None else "POST", f"/api/v2/{path}{query}", body, headers)
            answer = link.getresponse()
            return answer.status, answer.headers, answer.read().decode()
        finally:
            link.close()

    def test_qbittorrent_api(self):
        """The calls that Sonarr and Radarr make, in their order."""
        port = free_port()
        c = self.core(settings={"qbt_enabled": True, "qbt_port": port, "seed_ratio_limit": 150})
        self.assertTrue(c.ok("GET", "/remote")["qbt_open"])
        self.assertEqual(self.qbt(port, "app/webapiVersion")[0], 403)
        status, headers, text = self.qbt(port, "auth/login", {"username": "admin", "password": "wrong"})
        self.assertEqual((text, headers["Set-Cookie"]), ("Fails.", None))
        status, headers, text = self.qbt(port, "auth/login", {"username": "admin", "password": c.token})
        self.assertEqual((status, text), (200, "Ok."))
        self.assertIn("HttpOnly", headers["Set-Cookie"])
        sid = headers["Set-Cookie"].split(";")[0]
        ask = lambda path, form=None, **k: self.qbt(port, path, form, sid, **k)
        get = lambda path, query="": json.loads(ask(path, query=query)[2])
        self.assertGreaterEqual(tuple(map(int, ask("app/webapiVersion")[2].split("."))), (2, 11, 0))
        p = get("app/preferences")
        self.assertEqual((p["save_path"], p["max_ratio_enabled"], p["max_ratio"], p["max_ratio_act"], p["queueing_enabled"], p["dht"]),
                         (str(c.data / "downloads"), True, 1.5, 0, True, False))
        self.assertEqual(get("torrents/categories"), {})
        self.assertEqual(ask("torrents/createCategory", {"category": "tv-sonarr", "savePath": "tv"})[0], 200)
        self.assertEqual(ask("torrents/createCategory", {"category": "tv-sonarr"})[0], 409)
        self.assertEqual(get("torrents/categories")["tv-sonarr"], {"name": "tv-sonarr", "savePath": "tv"})

        # A torrent file as multipart, with the share limits that Sonarr sends along.
        raw = base64.b64decode(self.torrents["multi"]["torrent"])
        form = {"category": "tv-sonarr", "stopped": "true", "ratioLimit": "2.5", "seedingTimeLimit": "-2", "sequentialDownload": "true"}
        self.assertEqual(ask("torrents/add", form, files={'a "b".torrent': raw})[::2], (200, "Ok."))
        self.assertEqual(ask("torrents/add", form, files={"x.torrent": raw})[0], 409)
        self.assertEqual(ask("torrents/add", {}, files={"x.torrent": b"nonsense"})[::2], (200, "Fails."))
        t, = wait_for("checked", lambda: (x := get("torrents/info", "?category=tv-sonarr")) and x[0]["state"] != "checkingDL" and x)
        self.assertEqual((t["name"], t["state"], t["size"], t["progress"], t["ratio_limit"], t["seeding_time_limit"], t["eta"], t["seq_dl"]),
                         ("multi", "stoppedDL", 20 * MB, 0, 2.5, -2, 8640000, True))
        self.assertEqual((t["save_path"], t["content_path"]), (str(c.data / "downloads" / "tv"), str(c.data / "downloads" / "tv" / "multi")))
        self.assertEqual(get("torrents/info", "?category=other"), [])
        ih = t["hash"]
        self.assertEqual(get("torrents/properties", f"?hash={ih.upper()}")["save_path"], t["save_path"])
        self.assertEqual(ask("torrents/properties", query="?hash=" + "0" * 40)[0], 404)
        self.assertEqual({f["name"] for f in get("torrents/files", f"?hash={ih}")}, {"multi/a.bin", "multi/b.bin", "multi/thư mục/tiếng Việt.bin"})

        self.seed("multi")
        for action in ("topPrio", "reannounce", "start"):
            self.assertEqual(ask("torrents/" + action, {"hashes": ih})[0], 200, action)
        wait_for("download", lambda: get("torrents/info", f"?hashes={ih}")[0]["progress"] == 1)
        wait_for("seeding", lambda: get("torrents/info", "?filter=completed")[0]["state"] in ("uploading", "stalledUP"))
        self.assertTrue((pathlib.Path(t["content_path"]) / "a.bin").exists())
        self.assertEqual(ask("torrents/setCategory", {"hashes": ih, "category": "unknown"})[0], 409)
        ask("torrents/createCategory", {"category": "đã xong"})
        self.assertEqual(ask("torrents/setCategory", {"hashes": ih, "category": "đã xong"})[0], 200)
        self.assertEqual(ask("torrents/setShareLimits", {"hashes": ih, "ratioLimit": "-1", "seedingTimeLimit": "60"})[0], 200)
        t, = get("torrents/info")
        self.assertEqual((t["category"], t["ratio_limit"], t["seeding_time_limit"]), ("đã xong", -1, 60))
        self.assertEqual(get("sync/maindata")["torrents"][ih]["name"], "multi")
        self.assertEqual(ask("torrents/pause", {"hashes": "all"})[0], 200)  # the name before version 2.11
        wait_for("stop", lambda: get("torrents/info")[0]["state"] == "stoppedUP")

        self.assertEqual(ask("torrents/add", {"urls": self.torrents["v2"]["magnet"] + "\n", "paused": "true"})[2], "Ok.")
        v2, = [x for x in get("torrents/info") if x["hash"] != ih]
        self.assertEqual((v2["hash"], v2["infohash_v1"]), (v2["infohash_v2"][:40], ""))
        self.assertEqual(ask("torrents/delete", {"hashes": f"{ih}|{v2['hash']}", "deleteFiles": "true"})[0], 200)
        self.assertEqual(get("torrents/info"), [])
        wait_for("files gone", lambda: not (pathlib.Path(t["content_path"]) / "a.bin").exists())

        # This port leads nowhere else, and the session ends with the logout or the setting.
        link = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
        link.request("GET", "/api/v1/status", headers={"Authorization": f"Bearer {c.token}"})
        self.assertEqual(link.getresponse().status, 404)
        link.close()
        self.assertEqual(ask("torrents/nonsense", {})[0], 404)
        self.assertEqual(ask("auth/logout", {})[0], 200)
        self.assertEqual(ask("torrents/info")[0], 403)
        c.ok("PATCH", "/settings", {"qbt_enabled": False})
        wait_for("closed", lambda: not accepts(port))

    # ---- API behaviour without a swarm ----

    def test_auth_and_errors(self):
        c = self.core()
        self.assertEqual(c.call("GET", "/status", token="wrong")[0], 401)
        self.assertEqual(c.call("GET", "/status", token="")[0], 401)
        self.assertEqual(c.call("GET", "/status", token=c.token + "x")[0], 401)
        self.assertEqual(c.call("GET", "/status", token=c.token[:-1])[0], 401)
        self.assertEqual(c.call("GET", "/status", headers={"Host": "evil.example:80"})[0], 403)
        self.assertEqual(c.call("GET", "/status")[0], 200)
        for method, path, body, status, code in (
                ("GET", "/nothing", None, 404, "not_found"),
                ("GET", "/torrents/1", None, 404, "not_found"),
                ("GET", "/torrents/abc", None, 404, "not_found"),
                ("PUT", "/torrents", {}, 405, "method_not_allowed"),
                ("POST", "/torrents", b"not json", 400, "invalid_json"),
                ("POST", "/torrents", {}, 400, "invalid_request"),
                ("POST", "/torrents", {"magnet": "magnet:?xt=nope"}, 400, "invalid_magnet"),
                ("POST", "/torrents", {"torrent": "%%%"}, 400, "invalid_torrent"),
                ("POST", "/torrents", {"torrent": base64.b64encode(b"d3:fooe").decode()}, 400, "invalid_torrent"),
                ("POST", "/torrents", {"magnet": self.torrents["v1"]["magnet"], "save_path": "relative"}, 400, "invalid_request"),
                ("POST", "/torrents", {"magnet": self.torrents["v1"]["magnet"], "surprise": 1}, 400, "invalid_request")):
            with self.subTest(method=method, path=path, body=body):
                got, answer = c.call(method, path, body)
                self.assertEqual((got, answer["error"]["code"]), (status, code))
        self.assertEqual(c.ok("GET", "/torrents"), [])
        self.assertEqual(c.stop(), 0)

    def test_openapi_matches_the_server(self):
        c = self.core()
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "paused": True})["id"]
        feed = c.ok("POST", "/feeds", {"url": "http://127.0.0.1:9/feed"})["id"]
        doc = json.loads(urllib.request.urlopen(c.url + "/api/v1/openapi.json", timeout=5).read())
        for path, item in doc["paths"].items():
            for method in ("get", "post", "patch", "put", "delete"):
                if path in ("/events", "/shutdown", "/openapi.json") or (path, method) in (("/torrents/{id}", "delete"), ("/feeds/{feed}", "delete")):
                    continue
                with self.subTest(method=method, path=path):
                    status = c.call(method.upper(), path.replace("{id}", str(tid)).replace("{feed}", str(feed)).replace("{index}", "0"), {} if method in ("post", "patch", "put") else None)[0]
                    self.assertNotIn(status, (404, 500))
                    self.assertEqual(status != 405, method in item)
        torrent, schema = c.ok("GET", f"/torrents/{tid}"), doc["components"]["schemas"]
        self.assertEqual(set(torrent), set(schema["Torrent"]["properties"]))
        self.assertEqual(set(c.ok("GET", "/status")), set(schema["Status"]["properties"]))
        self.assertEqual(set(c.ok("GET", f"/torrents/{tid}/files")[0]), set(schema["File"]["properties"]))
        self.assertEqual(set(c.ok("GET", "/feeds")[0]), set(schema["Feed"]["properties"]))
        self.assertEqual(set(c.ok("GET", "/create")), set(schema["Creation"]["properties"]))
        self.assertEqual(set(c.ok("PUT", "/rules", [{"name": "x"}])[0]), set(schema["Rule"]["properties"]))
        self.assertEqual(set(c.ok("GET", "/settings")),
                         set(schema["SettingsPatch"]["properties"]) - {"proxy_password"} | {"proxy_password_set"})

    def test_settings_changes_are_logged(self):
        c = self.core()
        c.ok("PATCH", "/settings", {"alt_speed": True, "proxy_password": "geheim1234567"})
        c.call("PATCH", "/settings", {"alt_speed": False}, headers={"X-Client": "ui"})
        c.call("PATCH", "/settings", {"alt_speed": True}, headers={"X-Client": "<script>"})
        c.ok("PATCH", "/settings", {"alt_speed": True})  # nothing changes, nothing is logged
        c.stop()
        lines = [json.loads(x) for x in (c.data / "core.log").read_text().splitlines() if '"settings changed"' in x]
        self.assertEqual([(x["by"], x["changes"]) for x in lines], [("api", {"proxy_password": "(not shown)", "alt_speed": True}),
                                                                   ("ui", {"alt_speed": False}), ("api", {"alt_speed": True})])
        self.assertNotIn("geheim", (c.data / "core.log").read_text())

    def test_settings(self):
        c = self.core()
        c.ok("PATCH", "/settings", {"upload_rate_limit": 12345, "proxy_password": "hunter2hunter2"})
        s = c.ok("GET", "/settings")
        self.assertEqual((s["upload_rate_limit"], s["proxy_password_set"]), (12345, True))
        self.assertNotIn("hunter2", json.dumps(s))
        for bad in ({"upload_rate_limit": -1}, {"upload_rate_limit": "1"}, {"dht": 1}, {"encryption": "maybe"},
                    {"listen_port": 70000}, {"download_dir": "relative"}, {"listen_address": "x"}, {"unknown": 1}, {"schedule": "012"}, {"schedule": "3" * 168},
                    {"ip_filter_file": str(self.root / "no such file")}, {"seed_ratio_limit": -1}, {"webhook_url": "ftp://x"}, {"stun_server": "x"}, {"network_interface": "a,b"}):
            with self.subTest(bad=bad):
                self.assertEqual(c.call("PATCH", "/settings", {"active_seeds": 77, **bad})[0], 400)
        self.assertNotEqual(c.ok("GET", "/settings")["active_seeds"], 77)  # all or nothing
        token = c.token
        c.stop()
        c.start()
        self.assertEqual(c.ok("GET", "/settings")["upload_rate_limit"], 12345)
        self.assertEqual(c.token, token)

    def test_inspect(self):
        c = self.core()
        i = c.ok("POST", "/inspect", {"torrent": self.torrents["multi"]["torrent"]})
        self.assertEqual((i["name"], i["size"], len(i["files"]), i["duplicate"]), ("multi", 20 * MB, 3, False))
        i = c.ok("POST", "/inspect", {"magnet": self.torrents["v1"]["magnet"]})
        self.assertEqual((i["size"], i["files"], i["duplicate"]), (None, [], False))
        c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "paused": True})
        self.assertTrue(c.ok("POST", "/inspect", {"magnet": self.torrents["v1"]["magnet"]})["duplicate"])
        self.assertEqual(c.call("POST", "/inspect", {"magnet": "x"})[0], 400)

    def test_web_root(self):
        web = self.root / "web"
        (web / "assets").mkdir(parents=True)
        (web / "index.html").write_text("<p>hello")
        (web / "assets/a-1.js").write_text("1")
        (web / "secret.txt").write_text("no")
        (self.root / "outside.html").write_text("no")
        # On Windows in the form that the desktop shell passes.
        c = self.core(arguments=("--web-root", ("\\\\?\\" if os.name == "nt" else "") + str(web.resolve())))

        def fetch(target):  # http.client sends the path as it is
            link = http.client.HTTPConnection(c.url.removeprefix("http://"))
            link.request("GET", target)
            r = link.getresponse()
            result = r.status, r.read(), r.headers
            link.close()
            return result
        status, body, headers = fetch("/")
        self.assertEqual((status, body, headers["Content-Type"]), (200, b"<p>hello", "text/html; charset=utf-8"))
        self.assertIn("default-src 'self'", headers["Content-Security-Policy"])
        self.assertIn("immutable", fetch("/assets/a-1.js")[2]["Cache-Control"])
        for target in ("/../outside.html", "/..%2foutside.html", "/assets/../../outside.html", "/..\\outside.html", "/secret.txt",
                       "/assets", "/nothing.js", "//index.html:x", "/" + str(self.root / "outside.html").replace("\\", "/"),
                       "/" + (self.root / "outside.html").as_posix().removeprefix(self.root.drive), "/assets//a-1.js", "?x", "index.html"):
            with self.subTest(target=target):
                self.assertEqual(fetch(target)[0], 404)
        self.assertEqual(fetch("/api/v1/status")[0], 401)

    def test_second_core_on_the_same_data_is_refused(self):
        c = self.core()
        r = subprocess.run([CORE, "--data-dir", str(c.data), "--listen", "127.0.0.1:0"], capture_output=True, text=True, timeout=20)
        self.assertEqual(r.returncode, 1)
        self.assertIn("locked", r.stderr)
        self.assertEqual(c.call("GET", "/status")[0], 200)

    @unittest.skipIf(os.name == "nt", "POSIX permissions")
    def test_secrets_are_private(self):
        c = self.core()
        for name in ("core.db", "core.db-wal", "api.json"):
            self.assertEqual((c.data / name).stat().st_mode & 0o777, 0o600, name)

    # ---- downloads ----

    def test_download_every_kind(self):
        c = self.core()
        for key in ("v1", "v2", "hybrid"):
            for source in ("torrent", "magnet"):
                with self.subTest(key=key, source=source):
                    self.reset_tracker()
                    self.seed(key)
                    out = self.root / f"out-{key}-{source}"
                    tid = c.ok("POST", "/torrents", {source: self.torrents[key][source], "save_path": str(out)})["id"]
                    t = self.wait_state(c, tid, "seeding")
                    self.assertEqual((t["progress"], t["size"]), (1, 64 * MB))
                    self.assertEqual((t["info_hash_v1"] is not None, t["info_hash_v2"] is not None), (key != "v2", key != "v1"))
                    self.assertEqual(sha256(out / "single.bin"), sha256(self.src / "single.bin"))
                    self.assertEqual(c.call("POST", "/torrents", {source: self.torrents[key][source]})[0], 409)
                    self.assertEqual(c.ok("GET", f"/torrents/{tid}/trackers")[0]["state"], "working")
                    pieces = c.ok("GET", f"/torrents/{tid}/pieces")
                    self.assertEqual((pieces["count"], base64.b64decode(pieces["have"])), (64, b"\xff" * 8))
                    c.ok("DELETE", f"/torrents/{tid}?delete_files=true")
                    wait_for("files deleted", lambda: not (out / "single.bin").exists())
        self.assertEqual(c.ok("GET", "/torrents"), [])

    def test_file_priorities(self):
        c = self.core()
        self.seed("multi")
        out = self.root / "out-priorities"
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "save_path": str(out), "paused": True})["id"]
        files = c.ok("GET", f"/torrents/{tid}/files")
        wanted = next(f for f in files if f["path"].endswith("tiếng Việt.bin"))
        c.ok("PATCH", f"/torrents/{tid}/files", {"priorities": {str(f["index"]): 0 for f in files if f is not wanted}})
        self.assertEqual(c.call("PATCH", f"/torrents/{tid}/files", {"priorities": {"99": 1}})[0], 400)
        c.ok("PATCH", f"/torrents/{tid}", {"paused": False})
        self.assertEqual(self.wait_state(c, tid, "finished")["size"], 4 * MB)
        self.assertEqual(sha256(out / "multi/thư mục/tiếng Việt.bin"), sha256(self.src / "multi/thư mục/tiếng Việt.bin"))
        self.assertEqual({f["path"]: f["priority"] for f in c.ok("GET", f"/torrents/{tid}/files")}[wanted["path"]], 4)
        # Changing the mind later fetches the rest.
        c.ok("PATCH", f"/torrents/{tid}/files", {"priorities": {str(f["index"]): 4 for f in files}})
        self.wait_state(c, tid, "seeding")
        self.assertEqual(sha256(out / "multi/a.bin"), sha256(self.src / "multi/a.bin"))

    def test_limit_pause_move(self):
        c = self.core()
        self.seed("v1")
        a, b = self.root / "move-a", self.root / "move-b"
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(a), "paused": True})["id"]
        self.assertEqual(c.ok("PATCH", f"/torrents/{tid}", {"download_limit": 8 * MB})["download_limit"], 8 * MB)
        c.ok("PATCH", f"/torrents/{tid}", {"paused": False})
        time.sleep(4)
        c.ok("PATCH", f"/torrents/{tid}", {"paused": True})
        done = self.wait_state(c, tid, "paused")["done"]
        self.assertTrue(8 * MB < done < 56 * MB, done)  # about 32 MB; without the limit it would be finished
        time.sleep(1)
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["state"], "paused")
        c.ok("PATCH", f"/torrents/{tid}", {"save_path": str(b)})
        wait_for("move", lambda: (b / "single.bin").exists() and not (a / "single.bin").exists())
        c.ok("PATCH", f"/torrents/{tid}", {"paused": False, "download_limit": 0})
        self.wait_state(c, tid, "seeding")
        self.assertEqual(sha256(b / "single.bin"), sha256(self.src / "single.bin"))

    def test_queue(self):
        c = self.core(settings={"active_downloads": 1})
        ids = [c.ok("POST", "/torrents", {"torrent": self.torrents[k]["torrent"], "save_path": str(self.root / f"q-{k}")})["id"]
               for k in ("v1", "multi")]
        states = lambda: [c.ok("GET", f"/torrents/{i}")["state"] for i in ids]
        wait_for("one active download", lambda: states() == ["downloading", "queued"])
        c.ok("PATCH", f"/torrents/{ids[1]}", {"queue": "top"})
        wait_for("the other one", lambda: states() == ["queued", "downloading"], 60)
        c.ok("PATCH", "/settings", {"active_downloads": -1})
        wait_for("both", lambda: states() == ["downloading", "downloading"], 60)

    def test_core_to_core(self):
        """One core seeds to another: upload works, and the peer list shows it."""
        a, b = self.core("seed-side"), self.core("get-side", {"download_rate_limit": 16 * MB})
        a.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.src)})
        self.wait_state(a, 1, "seeding")
        b.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.root / "c2c")})
        peer = wait_for("peer", lambda: b.ok("GET", "/torrents/1/peers"), 45)[0]
        self.assertIn(peer["transport"], ("tcp", "utp"))
        self.wait_state(b, 1, "seeding")
        wait_for("upload counted", lambda: a.ok("GET", "/torrents/1")["uploaded"] >= 64 * MB)

    # ---- labels, limits, schedule, automation ----

    def serve(self, pages):
        """A web server on 127.0.0.1; pages maps a path to bytes, or to a string to redirect to."""
        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                page = pages.get(self.path)
                self.send_response(404 if page is None else 302 if isinstance(page, str) else 200)
                if isinstance(page, str):
                    self.send_header("Location", page)
                self.send_header("Content-Length", str(len(page) if isinstance(page, bytes) else 0))
                self.end_headers()
                if isinstance(page, bytes):
                    self.wfile.write(page)
        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(lambda: (server.shutdown(), server.server_close()))
        return f"http://127.0.0.1:{server.server_port}"

    def test_labels(self):
        c = self.core()
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "paused": True, "label": "Nhạc"})["id"]
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["label"], "Nhạc")
        c.ok("PATCH", f"/torrents/{tid}", {"label": "Phim"})
        seed = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.src)})["id"]
        self.wait_state(c, seed, "seeding")
        c.ok("PATCH", f"/torrents/{seed}", {"super_seeding": True})  # only possible with complete data
        c.stop()
        c.start()
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["label"], "Phim")
        self.assertTrue(self.wait_state(c, seed, "seeding")["super_seeding"])

    def test_upgrade_from_version_0_1(self):
        c = self.core()
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "paused": True})["id"]
        c.stop()
        db = sqlite3.connect(c.data / "core.db")  # turn it back into what 0.1.0 wrote
        db.executescript("DROP TABLE feed_items; DROP TABLE feeds; DROP TABLE rule_episodes; ALTER TABLE torrents DROP COLUMN label;"
                         "ALTER TABLE torrents DROP COLUMN exempt; ALTER TABLE torrents DROP COLUMN ratio_limit; ALTER TABLE torrents DROP COLUMN time_limit; DROP TABLE watched_files; PRAGMA user_version=1;")
        db.close()
        c.start()
        t = c.ok("GET", f"/torrents/{tid}")
        self.assertEqual((t["name"], t["label"], t["state"]), ("single.bin", "", "paused"))
        self.assertEqual(c.ok("GET", "/feeds"), [])

    def test_alternative_limits_and_schedule(self):
        c = self.core()
        self.seed("v1")
        c.ok("PATCH", "/settings", {"limit_local_peers": True, "alt_speed": True, "alt_download_rate_limit": 4 * MB})
        wait_for("limited", lambda: c.ok("GET", "/status")["mode"] == "limited")
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.root / "alt")})["id"]
        wait_for("start", lambda: c.ok("GET", f"/torrents/{tid}")["done"] > 0)
        time.sleep(4)
        self.assertLess(c.ok("GET", f"/torrents/{tid}")["done"], 36 * MB)  # about 16 MB
        c.ok("PATCH", "/settings", {"schedule_enabled": True, "schedule": "2" * 168})
        wait_for("stopped", lambda: c.ok("GET", "/status")["mode"] == "stopped")
        self.wait_state(c, tid, "queued")
        done = c.ok("GET", f"/torrents/{tid}")["done"]
        time.sleep(2)
        self.assertLess(c.ok("GET", f"/torrents/{tid}")["done"] - done, 2 * MB)
        c.stop()
        c.start()  # still stopped after a restart
        self.assertEqual(c.ok("GET", "/status")["mode"], "stopped")
        time.sleep(1.5)
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["state"], "queued")
        c.ok("PATCH", "/settings", {"schedule_enabled": False, "alt_speed": False})
        self.wait_state(c, tid, "seeding")
        # One hour only: exactly the current one is limited.
        now = time.localtime()
        hour = now.tm_wday * 24 + now.tm_hour
        c.ok("PATCH", "/settings", {"schedule_enabled": True, "schedule": "".join("1" if h in (hour, (hour + 1) % 168) else "0" for h in range(168))})
        wait_for("limited", lambda: c.ok("GET", "/status")["mode"] == "limited")

    def test_seed_limits(self):
        a = self.core("ratio-a")
        tid = a.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.src)})["id"]
        self.wait_state(a, tid, "seeding")
        a.ok("PATCH", "/settings", {"seed_ratio_limit": 90})
        b = self.core("ratio-b")
        b.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.root / "ratio")})
        self.wait_state(b, 1, "seeding")
        self.wait_state(a, tid, "paused")
        a.ok("PATCH", f"/torrents/{tid}", {"paused": False})  # the user wants to go on: an exception
        self.wait_state(a, tid, "seeding")
        time.sleep(3)
        self.assertEqual(a.ok("GET", f"/torrents/{tid}")["state"], "seeding")
        a.stop()
        a.start()
        self.wait_state(a, tid, "seeding")
        time.sleep(3)
        self.assertEqual(a.ok("GET", f"/torrents/{tid}")["state"], "seeding")

    def test_watched_folders(self):
        raw = {k: base64.b64decode(v["torrent"]) for k, v in self.torrents.items()}
        store, out, other = self.root / "kho torrent", self.root / "ra", self.root / "kho 2"
        for d in (store / "Phim" / "Hài", other):
            d.mkdir(parents=True)
        (store / "có sẵn.torrent").write_bytes(raw["v1"])
        (store / "ghi chú.txt").write_bytes(b"x")
        c = self.core()
        places = lambda: {t["name"]: t["save_path"] for t in c.ok("GET", "/torrents")}
        c.ok("PATCH", "/settings", {"watch_folders": [
            {"path": str(store), "save_path": str(out), "label": "tự động", "keep_folders": True, "paused": True}, {"path": str(other), "paused": True}]})
        wait_for("the file that was there", lambda: places() == {"single.bin": str(out)})
        self.assertEqual(self.wait_state(c, c.ok("GET", "/torrents")[0]["id"], "paused")["label"], "tự động")

        # Copied later into a subfolder, at first only half of it.
        late = store / "Phim" / "Hài" / "sau.TORRENT"
        late.write_bytes(raw["multi"][:200])
        time.sleep(4)
        self.assertEqual(len(places()), 1)
        late.write_bytes(raw["multi"])
        wait_for("the late file", lambda: places().get("multi") == str(out / "Phim" / "Hài"))
        (other / "x.torrent").write_bytes(raw["multi"])  # known already
        (other / "hỏng.torrent").write_bytes(b"nonsense")
        time.sleep(4)
        self.assertEqual(sorted(p.name for p in store.rglob("*") if p.is_file()), ["có sẵn.torrent", "ghi chú.txt", "sau.TORRENT"])

        # What the user removes stays away, also after a restart, until the file itself is new.
        for t in c.ok("GET", "/torrents"):
            c.ok("DELETE", f"/torrents/{t['id']}")
        time.sleep(7)
        self.assertEqual(places(), {})
        c.stop()
        c.start()
        time.sleep(7)
        self.assertEqual(places(), {})
        late.unlink()
        time.sleep(7)
        late.write_bytes(raw["multi"])
        wait_for("the file that came back", lambda: list(places()) == ["multi"])

        # Torrent files among the downloads are not for us.
        inside = store / "tải về"
        c.ok("PATCH", "/settings", {"watch_folders": [{"path": str(store), "save_path": str(inside), "paused": True}]})
        (inside / "a").mkdir(parents=True)
        (inside / "a" / "lạ.torrent").write_bytes(raw["v2"])
        time.sleep(7)
        self.assertEqual(list(places()), ["multi"])
        for bad in ([{"path": "relative"}], [{"save_path": str(out)}], [{"path": str(store)}, {"path": str(store)}], [{"path": str(store), "x": 1}],
                    [{"path": str(store), "paused": 1}], [{"path": str(self.root / "không có")}], [1], "x"):
            with self.subTest(bad=bad):
                self.assertEqual(c.call("PATCH", "/settings", {"watch_folders": bad})[0], 400)
        c.ok("PATCH", "/settings", {"watch_folders": []})

    def test_upgrade_from_version_0_3(self):
        c, watch = self.core(), self.root / "cũ"
        watch.mkdir()
        c.stop()
        db = sqlite3.connect(c.data / "core.db")
        saved = json.loads(db.execute("SELECT value FROM kv WHERE key = 'settings'").fetchone()[0]) if db.execute("SELECT 1 FROM kv WHERE key = 'settings'").fetchone() else {}
        saved.pop("watch_folders", None)
        db.execute("INSERT OR REPLACE INTO kv VALUES ('settings', ?)", (json.dumps({**saved, "watch_dir": str(watch)}).encode(),))
        db.executescript("DROP TABLE watched_files; PRAGMA user_version=3;")
        db.close()
        c.start()
        self.assertEqual(c.ok("GET", "/settings")["watch_folders"],
                         [{"path": str(watch), "save_path": "", "label": "", "subfolders": False, "keep_folders": False, "paused": False}])
        (watch / "a.torrent").write_bytes(base64.b64decode(self.torrents["multi"]["torrent"]))
        wait_for("added", lambda: [(t["name"], t["save_path"]) for t in c.ok("GET", "/torrents")] == [("multi", str(c.data / "downloads"))])

    def test_ip_filter(self):
        c = self.core()
        self.seed("v1")
        lists = {"bad": "hello\nworld\n", "good": "# comment\nsome text:10.0.0.1-10.0.0.9\n127.000.000.000 - 127.000.000.255 , 000 , local\n"
                 "192.0.2.0/24\n001.002.003.004 - 001.002.003.005 , 200 , allowed\n2001:db8::/32\nrubbish\n"}
        for name, content in lists.items():
            (self.root / f"{name}.dat").write_text(content)
        self.assertEqual(c.call("PATCH", "/settings", {"ip_filter_file": str(self.root / "bad.dat"), "active_seeds": 3})[0], 400)
        self.assertEqual(c.ok("GET", "/settings")["active_seeds"], 10)
        c.ok("PATCH", "/settings", {"ip_filter_file": str(self.root / "good.dat")})
        self.assertEqual(c.ok("GET", "/status")["ip_filter_rules"], 4)
        c.stop()
        c.start()
        self.assertEqual(c.ok("GET", "/status")["ip_filter_rules"], 4)
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.root / "filtered")})["id"]
        time.sleep(5)
        self.assertEqual(c.ok("GET", f"/torrents/{tid}")["done"], 0)  # the only seeder is 127.0.0.1
        c.ok("PATCH", "/settings", {"ip_filter_file": ""})
        c.ok("POST", f"/torrents/{tid}/reannounce")
        self.wait_state(c, tid, "seeding")

    def test_add_by_url(self):
        c = self.core()
        web = self.serve({"/a.torrent": base64.b64decode(self.torrents["v1"]["torrent"]), "/moved": "/a.torrent", "/page": b"<html>",
                          "/magnet": self.torrents["v2"]["magnet"], "/loop": "/loop"})
        self.assertEqual(c.ok("POST", "/inspect", {"url": web + "/moved"})["name"], "single.bin")
        c.ok("POST", "/torrents", {"url": web + "/moved", "paused": True})
        self.assertIsNotNone(c.ok("POST", "/torrents", {"url": web + "/magnet", "paused": True})["info_hash_v2"])
        for url, status in ((web + "/page", 502), (web + "/missing", 502), (web + "/loop", 502), ("file:///etc/passwd", 400), ("http://127.0.0.1:9/", 502)):
            with self.subTest(url=url):
                self.assertEqual(c.call("POST", "/torrents", {"url": url})[0], status)

    @unittest.skipUnless(shutil.which("openssl"), "needs openssl")
    def test_https_needs_a_valid_certificate(self):
        key, cert = self.root / "key.pem", self.root / "cert.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=localhost", "-addext",
                        "subjectAltName=DNS:localhost", "-keyout", str(key), "-out", str(cert)], check=True, capture_output=True)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        server = ThreadingHTTPServer(("127.0.0.1", 0), BaseHTTPRequestHandler)
        server.socket = context.wrap_socket(server.socket, server_side=True)
        server.handle_error = lambda *_: None
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(lambda: (server.shutdown(), server.server_close()))
        c = self.core()
        status, answer = c.call("POST", "/torrents", {"url": f"https://localhost:{server.server_port}/a.torrent"})
        self.assertEqual((status, answer["error"]["code"]), (502, "fetch_failed"))
        self.assertRegex(answer["error"]["message"].lower(), "certificate|trust|issuer")

    def test_rss(self):
        c = self.core()
        torrent = base64.b64decode(self.torrents["v1"]["torrent"])
        def feed(*titles):
            items = "".join(f"<item><title>{t}</title><guid>{t}</guid><link>/page</link><pubDate>Wed, 16 Dec 2026 0{i}:00:00 GMT</pubDate>"
                            f'<enclosure url="{web}/{i}.torrent" type="application/x-bittorrent" length="1"/></item>' for i, t in enumerate(titles))
            return f'<?xml version="1.0"?><rss version="2.0"><channel><title>Kênh thử</title>{items}</channel></rss>'.encode()
        pages = {"/0.torrent": b"broken", "/1.torrent": torrent, "/2.torrent": base64.b64decode(self.torrents["v2"]["torrent"]),
                 "/3.torrent": base64.b64decode(self.torrents["multi"]["torrent"]), "/html": b"<html><body>no</body></html>"}
        web = self.serve(pages)
        pages["/feed"] = feed("Show.S01E01.720p", "Show.S01E02.1080p.WEB", "Show.1x02.1080p.PROPER", "Other.S01E02.1080p")
        pages["/atom"] = (f'<feed xmlns="http://www.w3.org/2005/Atom"><title>Atom</title><entry><title>Tin</title><id>x1</id>'
                          f'<link href="{web}/3.torrent"/><updated>2026-12-16T09:30:00+07:00</updated></entry></feed>').encode()
        fid = c.ok("POST", "/feeds", {"url": web + "/feed"})["id"]
        items = wait_for("items", lambda: c.ok("GET", f"/feeds/{fid}/items"))
        self.assertEqual([i["title"] for i in items][0], "Other.S01E02.1080p")  # newest first
        self.assertEqual(wait_for("title", lambda: (f := c.ok("GET", "/feeds")[0])["title"] != f["url"] and f)["title"], "Kênh thử")
        self.assertEqual(c.ok("GET", "/torrents"), [])  # nothing without a rule
        test = lambda f: sorted(c.ok("POST", "/rules/test", {"filter": f}))
        self.assertEqual(test("show 1080P"), ["Show.1x02.1080p.PROPER", "Show.S01E02.1080p.WEB"])
        self.assertEqual(test("show -proper|web"), ["Show.S01E01.720p"])
        self.assertEqual(test("s01e?2*1080p other|web"), ["Other.S01E02.1080p", "Show.S01E02.1080p.WEB"])
        self.assertEqual((test(""), test("nothing")), ([], []))
        self.assertEqual(c.call("PUT", "/rules", [{"name": "a"}, {"name": "a"}])[0], 400)
        c.ok("PUT", "/rules", [{"name": "show", "filter": "show 1080p", "feeds": [fid], "label": "TV", "paused": True, "once_per_episode": True}])
        added = wait_for("rule", lambda: c.ok("GET", "/torrents"))
        wait_for("both handled", lambda: sum(i["added"] for i in c.ok("GET", f"/feeds/{fid}/items")) == 2)
        self.wait_state(c, added[0]["id"], "paused")
        self.assertEqual([t["label"] for t in c.ok("GET", "/torrents")], ["TV"])  # the second one is the same episode
        # A broken torrent is tried three times, then reported.
        c.ok("PUT", "/rules", [{"name": "broken", "filter": "720p"}])
        for _ in range(3):
            c.ok("POST", f"/feeds/{fid}/refresh")
            wait_for("refresh", lambda: not c.ok("GET", "/feeds")[0]["updating"])
            time.sleep(0.5)
        self.assertIn("does not lead to a torrent", next(i for i in c.ok("GET", f"/feeds/{fid}/items") if "720p" in i["title"])["error"])
        aid = c.ok("POST", "/feeds", {"url": web + "/atom"})["id"]
        item = wait_for("atom", lambda: c.ok("GET", f"/feeds/{aid}/items"))[0]
        self.assertEqual((item["title"], item["published"]), ("Tin", 1797388200))
        self.assertEqual(c.call("POST", "/feeds", {"url": web + "/atom"})[0], 409)
        hid = c.ok("POST", "/feeds", {"url": web + "/html"})["id"]
        wait_for("error", lambda: c.ok("GET", "/feeds")[-1]["error"])
        c.ok("DELETE", f"/feeds/{hid}")
        c.stop()
        c.start()
        self.assertEqual(len(c.ok("GET", "/feeds")), 2)
        self.assertEqual([r["name"] for r in c.ok("GET", "/rules")], ["broken"])

    def test_create_and_seed(self):
        a = self.core("create-a")
        for kind, path in (("v1", self.src / "single.bin"), ("hybrid", self.src / "multi")):
            with self.subTest(kind=kind):
                a.ok("POST", "/create", {"path": str(path), "kind": kind, "trackers": [self.tracker_url + "/announce"], "comment": "xin chào",
                                         "private": True, "seed": True})
                made = wait_for("created", lambda: (j := a.ok("GET", "/create"))["state"] != "running" and j)
                self.assertEqual((made["state"], made["error"]), ("done", None))
                info = a.ok("POST", "/inspect", {"torrent": made["torrent"]})
                self.assertEqual((info["name"], info["duplicate"]), (path.name, True))
                b = self.core("create-b-" + kind)
                wait_for("seeding", lambda: a.ok("GET", "/torrents")[-1]["state"] == "seeding")
                time.sleep(1)
                out = self.root / f"created-{kind}"
                b.ok("POST", "/torrents", {"torrent": made["torrent"], "save_path": str(out)})
                self.wait_state(b, 1, "seeding")
                name = "single.bin" if kind == "v1" else "multi/thư mục/tiếng Việt.bin"
                self.assertEqual(sha256(out / name), sha256(self.src / name))
        for bad in ({"path": str(self.root / "missing")}, {"path": "relative"}, {}, {"path": str(self.src), "piece_size": 1000}):
            with self.subTest(bad=bad):
                self.assertEqual(a.call("POST", "/create", bad)[0], 400)
        a.ok("DELETE", "/create")
        self.assertEqual(a.ok("GET", "/create")["state"], "idle")

    def test_notices(self):
        c = self.core()
        self.seed("v1")
        self.assertEqual(c.ok("GET", "/notices"), {"last": 0, "items": []})
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(self.root / "notice")})["id"]
        n = wait_for("notice", lambda: c.ok("GET", "/notices")["items"])
        self.assertEqual([(x["kind"], x["id"], x["name"]) for x in n], [("finished", tid, "single.bin")])
        self.assertEqual(c.ok("GET", f"/notices?after={n[0]['seq']}")["items"], [])
        c.stop()
        c.start()
        time.sleep(2)
        self.assertEqual(c.ok("GET", "/notices")["items"], [])  # loading a complete torrent is no news

    def test_remote_port(self):
        c = self.core()
        self.assertEqual(c.ok("GET", "/remote"), {"open": False, "error": None, "addresses": [], "qbt_open": False, "qbt_error": None})
        with socket.socket() as busy:
            busy.bind(("0.0.0.0", 0))
            busy.listen()
            c.ok("PATCH", "/settings", {"remote_enabled": True, "remote_port": busy.getsockname()[1]})
            self.assertIsNotNone(c.ok("GET", "/remote")["error"])
        port = free_port()
        c.ok("PATCH", "/settings", {"remote_port": port})
        self.assertTrue(c.ok("GET", "/remote")["open"])
        def status(token):
            request = urllib.request.Request(f"http://127.0.0.1:{port}/api/v1/status", headers={"Authorization": f"Bearer {token}", "Host": "nas.home"})
            try:
                with urllib.request.urlopen(request, timeout=5) as answer:
                    return answer.status
            except urllib.error.HTTPError as e:
                with e:
                    return e.code
        self.assertEqual((status(c.token), status("wrong")), (200, 401))
        c.ok("PATCH", "/settings", {"remote_enabled": False})
        def closed():
            try:
                status(c.token)
            except OSError:
                return True
        wait_for("closed", closed)

    # ---- live updates ----

    def test_events(self):
        c = self.core()
        bad = WebSocket(c)
        bad.send(json.dumps({"token": "wrong"}))
        self.assertIsNone(bad.receive())
        bad.close()
        by_header = WebSocket(c, f"Authorization: Bearer {c.token}\r\n")
        self.assertEqual(by_header.receive()["type"], "snapshot")
        by_header.close()
        ws = WebSocket(c)
        self.addCleanup(ws.close)
        ws.send(json.dumps({"token": c.token}))
        first = ws.receive()
        self.assertEqual((first["type"], first["torrents"]), ("snapshot", []))
        self.seed("v1", up_kib=32 * 1024)
        tid = c.ok("POST", "/torrents", {"magnet": self.torrents["v1"]["magnet"], "save_path": str(self.root / "ev")})["id"]
        seen, end = [], time.monotonic() + 30
        while time.monotonic() < end:
            m = ws.receive()
            self.assertEqual(m["type"], "update")
            seen += [t for t in m["changed"] if t["id"] == tid]
            if seen and seen[-1]["state"] == "seeding":
                break
        self.assertEqual(seen[-1]["progress"], 1)
        self.assertTrue(any(0 < t["progress"] < 1 and t["download_rate"] > 0 for t in seen), seen)
        c.ok("DELETE", f"/torrents/{tid}")
        wait_for("removed event", lambda: tid in ws.receive()["removed"], 10)

    # ---- restarts ----

    def partial_download(self, c, out):
        """Downloads about half of the 64 MB file, slowly, and leaves it running."""
        self.seed("v1", up_kib=8 * 1024)
        tid = c.ok("POST", "/torrents", {"magnet": self.torrents["v1"]["magnet"], "save_path": str(out)})["id"]
        wait_for("half", lambda: c.ok("GET", f"/torrents/{tid}")["done"] > 32 * MB, 60)
        return tid

    def test_clean_restart_continues_without_a_check(self):
        c, out = self.core(), self.root / "clean"
        tid = self.partial_download(c, out)
        done = c.ok("GET", f"/torrents/{tid}")["done"]
        self.assertEqual(c.stop(), 0)
        c.start()
        t = self.wait_state(c, tid, "downloading")
        self.assertGreaterEqual(t["done"], done)
        self.assertIn('"rechecking":0', (c.data / "core.log").read_text().splitlines()[-2])
        self.wait_state(c, tid, "seeding")
        self.assertEqual(sha256(out / "single.bin"), sha256(self.src / "single.bin"))

    def test_kill_loses_no_progress(self):
        c, out = self.core(), self.root / "kill"
        tid = self.partial_download(c, out)
        done = c.ok("GET", f"/torrents/{tid}")["done"]
        c.kill()
        c.start()
        self.assertIn('"rechecking":1', (c.data / "core.log").read_text())
        t = wait_for("check", lambda: (t := c.ok("GET", f"/torrents/{tid}"))["state"] != "checking" and t)
        # `done` counts blocks; a piece that was incomplete at the kill cannot be verified and is fetched again.
        self.assertGreaterEqual(t["done"], done - 8 * MB)
        self.wait_state(c, tid, "seeding")
        self.assertEqual(sha256(out / "single.bin"), sha256(self.src / "single.bin"))
        self.assertLess(c.ok("GET", f"/torrents/{tid}")["downloaded"], 64 * MB + 16 * MB)

    def test_kill_again_and_again(self):
        c, out = self.core(), self.root / "kills"
        self.seed("v1", up_kib=12 * 1024)
        tid = c.ok("POST", "/torrents", {"torrent": self.torrents["v1"]["torrent"], "save_path": str(out)})["id"]
        for _ in range(8):
            time.sleep(0.7)
            c.kill()
            c.start()
            self.assertEqual([t["id"] for t in c.ok("GET", "/torrents")], [tid])
        self.wait_state(c, tid, "seeding", timeout=90)
        self.assertEqual(sha256(out / "single.bin"), sha256(self.src / "single.bin"))

    def test_damaged_file_is_repaired_after_a_kill(self):
        """What a power cut does: the resume data says the piece is there, the disk disagrees."""
        c, out = self.core(), self.root / "damage"
        tid = self.partial_download(c, out)
        c.ok("PATCH", f"/torrents/{tid}", {"paused": True})  # saves resume data
        self.wait_state(c, tid, "paused")
        time.sleep(1)
        c.kill()
        with open(out / "single.bin", "r+b") as f:
            for i in range(0, 64, 2):
                f.seek(i * MB)
                f.write(b"\0" * 1000)
        c.start()
        c.ok("PATCH", f"/torrents/{tid}", {"paused": False})
        self.wait_state(c, tid, "seeding", timeout=90)
        self.assertEqual(sha256(out / "single.bin"), sha256(self.src / "single.bin"))

    def test_state_of_torrents_survives(self):
        c = self.core()
        tid = c.ok("POST", "/torrents", {"magnet": self.torrents["v2"]["magnet"], "save_path": str(self.root / "s"), "paused": True})["id"]
        c.ok("PATCH", f"/torrents/{tid}", {"upload_limit": 4096, "sequential": True})
        gone = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "paused": True})["id"]
        c.ok("DELETE", f"/torrents/{gone}")
        c.stop()
        c.start()
        self.assertEqual(len(c.ok("GET", "/torrents")), 1)
        t = c.ok("GET", f"/torrents/{tid}")
        self.assertEqual((t["state"], t["upload_limit"], t["sequential"]), ("paused", 4096, True))
        again = c.ok("POST", "/torrents", {"torrent": self.torrents["multi"]["torrent"], "paused": True})["id"]
        self.assertGreater(again, gone)  # ids are never used twice


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *sys.argv[3:]], verbosity=2)
