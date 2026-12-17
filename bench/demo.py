"""A core with made-up torrents in different states, to look at the user interface.

  python bench/demo.py <torrent-core> <tc> [extra magnets]

Everything is on 127.0.0.1 and in a temporary directory. Prints the address to open; runs until it is stopped.
"""
import base64
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "core" / "tests"))
import test_core as t  # noqa: E402  (reads the two paths from sys.argv)

ROOT = pathlib.Path(__file__).resolve().parent.parent
# name, MB per file, upload limit of its seeder in KiB/s (0 = no seeder), options when adding
DEMO = [("ubuntu-26.10-desktop-amd64.iso", {"": 700}, 3000, {}),
        ("Big Buck Bunny (2008)", {"Big Buck Bunny.mp4": 260, "Phụ đề/Tiếng Việt.srt": 1, "poster.jpg": 2}, 1200, {"sequential": True}),
        ("debian-13.2.0-amd64-netinst.iso", {"": 400}, 0, {}),
        ("Sintel.4K.archive", {"Sintel.mkv": 90, "readme.txt": 1}, 20000, {}),
        ("LibriVox - Số đỏ", {f"Chương {i:02}.mp3": 6 for i in range(1, 21)}, 2000, {"paused": True}),
        ("blender-5.1-windows-x64.zip", {"": 120}, 30000, {}),
        ("Wikipedia dump with a very long name that does not fit into the column 2026-12-01 enwiki-pages-articles-multistream.xml.bz2", {"": 150}, 800, {})]


class Feed(BaseHTTPRequestHandler):
    """A feed with made-up episodes; the links lead nowhere."""
    TITLES = [f"Phim bộ mẫu S02E{e:02}.{q}.WEB" for e in range(1, 9) for q in ("720p", "1080p")] + ["Phóng sự 2026-12-15 1080p", "Nhạc không lời - Tuyển tập 4"]

    def log_message(self, *_):
        pass

    def do_GET(self):
        items = "".join(f"<item><title>{x}</title><guid>{i}</guid><link>http://127.0.0.1:{self.server.server_port}/{i}.torrent</link>"
                        f"<pubDate>{(i % 15) + 1} Dec 2026 0{i % 9}:30:00 GMT</pubDate></item>" for i, x in enumerate(self.TITLES))
        body = f"<rss version='2.0'><channel><title>Kênh mẫu</title>{items}</channel></rss>".encode()
        self.send_response(200 if self.path == "/feed" else 404)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    extra = int(sys.argv[3]) if len(sys.argv) > 3 else 0
    with tempfile.TemporaryDirectory(prefix="tc-demo-", ignore_cleanup_errors=True) as d:
        d, port = pathlib.Path(d), t.free_port()
        tracker = f"http://127.0.0.1:{port}"
        children = [subprocess.Popen([sys.executable, str(t.HELPER), "127.0.0.1", str(port)])]
        try:
            t.wait_for("tracker", lambda: not time.sleep(0.5) and urllib.request.urlopen(tracker + "/reset").read())
            core = t.Core(d / "core", {"active_downloads": 4}, ("--web-root", str(ROOT / "ui/dist"), "--download-dir", str(d / "downloads")))
            children.append(core.proc)
            for n, (name, files, limit, options) in enumerate(DEMO):
                for file, mb in files.items():
                    path = d / "src" / name / file if file else d / "src" / name
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(os.urandom(2**20) * mb)
                torrent = d / f"{n}.torrent"
                made = subprocess.run([t.TC, "make", "v1", str(d / "src" / name), str(torrent), tracker + "/announce"], check=True, capture_output=True)
                count = f"{tracker}/count?hash={json.loads(made.stdout)['magnet'].split('urn:btih:')[1][:40]}"
                if limit:
                    children.append(subprocess.Popen([t.TC, "seed", str(torrent), str(d / "src"), "--bind", "127.0.0.1", "--port",
                                                      str(t.free_port()), "--up", str(limit)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
                    t.wait_for("seeder", lambda: urllib.request.urlopen(count).read() != b"0")
                core.ok("POST", "/torrents", {"torrent": base64.b64encode(torrent.read_bytes()).decode(), **options})
            for i in range(extra):
                core.ok("POST", "/torrents", {"magnet": f"magnet:?xt=urn:btih:{os.urandom(20).hex()}&dn=Torrent number {i}", "paused": i % 3 > 0})
            web = ThreadingHTTPServer(("127.0.0.1", 0), Feed)
            threading.Thread(target=web.serve_forever, daemon=True).start()
            core.ok("POST", "/feeds", {"url": f"http://127.0.0.1:{web.server_port}/feed"})
            for tid, label in ((1, "Linux"), (3, "Linux"), (2, "Phim"), (4, "Phim"), (5, "Sách nói")):
                core.ok("PATCH", f"/torrents/{tid}", {"label": label})
            print(f"{core.url}/#token={core.token}", flush=True)
            (ROOT / "build/demo.json").write_text(json.dumps({"url": core.url, "token": core.token, "torrents": str(d), "pid": core.proc.pid}))
            core.proc.wait()
        finally:
            for c in children:
                c.kill()
            for c in children:
                c.wait()


if __name__ == "__main__":
    main()
