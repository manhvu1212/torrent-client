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
                    status = c.call(method.upper(), path.replace("{id}", str(tid)).replace("{feed}", str(feed)), {} if method in ("post", "patch", "put") else None)[0]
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

    def test_settings(self):
        c = self.core()
        c.ok("PATCH", "/settings", {"upload_rate_limit": 12345, "proxy_password": "hunter2hunter2"})
        s = c.ok("GET", "/settings")
        self.assertEqual((s["upload_rate_limit"], s["proxy_password_set"]), (12345, True))
        self.assertNotIn("hunter2", json.dumps(s))
        for bad in ({"upload_rate_limit": -1}, {"upload_rate_limit": "1"}, {"dht": 1}, {"encryption": "maybe"},
                    {"listen_port": 70000}, {"download_dir": "relative"}, {"listen_address": "x"}, {"unknown": 1}, {"schedule": "012"}, {"schedule": "3" * 168},
                    {"watch_dir": "relative"}, {"ip_filter_file": str(self.root / "no such file")}, {"seed_ratio_limit": -1}):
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
                       "/" + (self.root / "outside.html").as_posix().removeprefix(self.root.drive), "/assets//a-1.js"):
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
                         "ALTER TABLE torrents DROP COLUMN exempt; PRAGMA user_version=1;")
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

    def test_watched_folder(self):
        c, watch = self.core(), self.root / "xem thư mục"
        watch.mkdir()
        c.ok("PATCH", "/settings", {"watch_dir": str(watch)})
        (watch / "đúng.torrent").write_bytes(base64.b64decode(self.torrents["multi"]["torrent"]))
        (watch / "hỏng.torrent").write_bytes(b"nonsense")
        (watch / "other.txt").write_bytes(b"x")
        wait_for("added", lambda: [t["name"] for t in c.ok("GET", "/torrents")] == ["multi"])
        wait_for("renamed", lambda: sorted(p.name for p in watch.iterdir()) == ["hỏng.torrent.invalid", "other.txt", "đúng.torrent.added"], 40)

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
        self.assertEqual(c.ok("GET", "/remote"), {"open": False, "error": None, "addresses": []})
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
