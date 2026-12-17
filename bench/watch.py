"""A core with a slowly downloading film, to try and to measure watching while downloading.

  python bench/watch.py <torrent-core> <tc> [upload limit of the seeder in KiB/s, default 3000] [--measure]

Needs ffmpeg. The films show a running clock, so a jump can be checked by eye. Everything is on 127.0.0.1 and in a
temporary directory. Prints the address to open, and the stream addresses; runs until it is stopped.
With --measure it jumps around in the film instead and prints how long the first and the second MiB take.
"""
import base64
import json
import pathlib
import random
import subprocess
import sys
import tempfile
import time
import urllib.request

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "core" / "tests"))
import test_core as t  # noqa: E402  (reads the two paths from sys.argv)

ROOT = pathlib.Path(__file__).resolve().parent.parent
SECONDS = 600


def film(target: pathlib.Path, codec: list[str]):
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", f"testsrc2=size=1280x720:rate=24:duration={SECONDS},noise=alls=20:allf=t",
                    "-f", "lavfi", "-i", f"sine=frequency=330:duration={SECONDS}", *codec, "-c:a", "aac", "-shortest", str(target)], check=True)


def measure(core, tid, play, up):
    """Like a viewer who jumps: every jump goes to a part that is missing, while the last answer is still being sent."""
    def missing():
        x = core.ok("GET", f"/torrents/{tid}/pieces")
        have = base64.b64decode(x["have"])
        return [i for i in range(x["count"]) if not have[i >> 3] >> (7 - (i & 7)) & 1], x["piece_size"]
    size, results, previous = play["size"], [], []
    random.seed(7)
    time.sleep(3)
    for _ in range(12):
        free, piece = missing()
        choice = [i for i in free if (i + 3) * piece < size and {i, i + 1, i + 2} <= set(free)]
        if not choice:
            break
        at = random.choice(choice) * piece + random.randrange(piece // 2)
        begin = time.monotonic()
        r = urllib.request.urlopen(urllib.request.Request(core.url + play["path"], headers={"Range": f"bytes={at}-"}), timeout=120)
        first = len(r.read(t.MB)) and time.monotonic() - begin
        r.read(t.MB)
        results.append((first, time.monotonic() - begin))
        for old in previous:
            old.close()
        previous = [r]  # a browser closes the old connection a moment after it has opened the new one
    print(f"  {up} KiB/s; one MiB takes {1024 / up:.2f} s at full speed")
    for i, name in enumerate(("first MiB", "two MiB")):
        v = sorted(r[i] for r in results)
        print(f"  {name}: median {v[len(v) // 2]:.2f} s, worst {v[-1]:.2f} s")


def main():
    numbers = [int(a) for a in sys.argv[3:] if a.isdigit()]
    up = numbers[0] if numbers else 3000
    with tempfile.TemporaryDirectory(prefix="tc-watch-", ignore_cleanup_errors=True) as d:
        d, port = pathlib.Path(d), t.free_port()
        films = d / "src" / "Phim thử"
        films.mkdir(parents=True)
        h264 = ["-c:v", "libx264", "-preset", "ultrafast", "-b:v", "2500k", "-maxrate", "3000k", "-bufsize", "5000k", "-g", "48", "-pix_fmt", "yuv420p"]
        film(films / "index at the end.mp4", h264)  # the hard case: a player has to read the end first
        film(films / "matroska.mkv", h264)
        (films / "matroska.vi.srt").write_text("\n".join(
            f"{i + 1}\n00:{i * 5 // 60:02}:{i * 5 % 60:02},000 --> 00:{i * 5 // 60:02}:{i * 5 % 60 + 4:02},500\nPhụ đề số {i + 1}\n" for i in range(SECONDS // 5)), encoding="utf-8")
        tracker = f"http://127.0.0.1:{port}"
        children = [subprocess.Popen([sys.executable, str(t.HELPER), "127.0.0.1", str(port)])]
        try:
            t.wait_for("tracker", lambda: not time.sleep(0.5) and urllib.request.urlopen(tracker + "/reset").read())
            subprocess.run([t.TC, "make", "v1", str(films), str(d / "f.torrent"), tracker + "/announce"], check=True, capture_output=True)
            children.append(subprocess.Popen([t.TC, "seed", str(d / "f.torrent"), str(d / "src"), "--bind", "127.0.0.1", "--port", str(t.free_port()),
                                              "--up", str(up)], stdout=subprocess.DEVNULL))
            time.sleep(2)
            core = t.Core(d / "core", {}, ("--web-root", str(ROOT / "ui/dist")))
            children.append(core.proc)
            tid = core.ok("POST", "/torrents", {"torrent": base64.b64encode((d / "f.torrent").read_bytes()).decode()})["id"]
            if "--measure" in sys.argv:
                return measure(core, tid, core.ok("POST", f"/torrents/{tid}/files/0/play"), up)
            print(f"{core.url}/#token={core.token}", flush=True)
            for f in core.ok("GET", f"/torrents/{tid}/files"):
                print(json.dumps({"size": f["size"], "url": core.url + core.ok("POST", f"/torrents/{tid}/files/{f['index']}/play")["path"]}), flush=True)
            core.proc.wait()
        finally:
            for c in children:
                c.kill()


if __name__ == "__main__":
    main()
