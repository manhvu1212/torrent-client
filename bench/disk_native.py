"""Disk write path of a native tc build: python bench/disk_native.py <tc> <rounds> "<name>: <tc get options>" ...

One seeder on 127.0.0.1, TCP only unless a case says --transport both, 1 GiB (or $SIZE_MB), cases interleaved. "flush_s" is the time Windows needs afterwards to put the
file on the disk: without it, a case that only fills the OS cache would look faster than it is.
"""
import ctypes
import json
import msvcrt
import os
import pathlib
import statistics
import subprocess
import sys
import tempfile
import time

import smoke_native as n

SIZE_MB = int(os.environ.get("SIZE_MB", 1024))


def flush(path) -> float:
    with open(path, "r+b") as f:
        start = time.perf_counter()
        if not ctypes.windll.kernel32.FlushFileBuffers(ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno()))):
            raise ctypes.WinError()
        return time.perf_counter() - start


def main():
    tc, rounds, cases = str(pathlib.Path(sys.argv[1]).resolve()), int(sys.argv[2]), sys.argv[3:]
    results = {}
    tracker = subprocess.Popen([sys.executable, str(pathlib.Path(__file__).with_name("helper.py")), "127.0.0.1", "18001"])
    try:
        n.wait_until(lambda: n.get("/reset") == "ok", "tracker")
        with tempfile.TemporaryDirectory(prefix="tc-disk-") as tmp:
            d = pathlib.Path(tmp)
            (d / "src").mkdir()
            with open(d / "src/data.bin", "wb") as f:
                for _ in range(SIZE_MB):
                    f.write(os.urandom(2**20))
            want = n.sha256(d / "src/data.bin")
            magnet = json.loads(subprocess.run([tc, "make", "v1", str(d / "src/data.bin"), str(d / "a.torrent"),
                                                n.TRACKER + "/announce"], capture_output=True, text=True, check=True).stdout)["magnet"]
            seeder = subprocess.Popen([tc, "seed", str(d / "a.torrent"), str(d / "src"), "--bind", "127.0.0.1",
                                       "--port", "18002"], stdout=subprocess.DEVNULL)
            try:
                n.wait_until(lambda: int(n.get("/count?hash=" + n.info_hash(magnet))) >= 1, "seeder")
                for rnd in range(rounds):
                    for case in cases[rnd % len(cases):] + cases[:rnd % len(cases)]:
                        name, _, opts = case.partition(":")
                        with tempfile.TemporaryDirectory(dir=d) as out:
                            r = subprocess.run([tc, "get", str(d / "a.torrent"), out, "--bind", "127.0.0.1", "--port", "18003",
                                                "--transport", "tcp", *opts.split()], capture_output=True, text=True, timeout=180)
                            secs = json.loads(r.stdout.splitlines()[0])["seconds"]
                            fl = flush(out + "/data.bin")
                            if n.sha256(out + "/data.bin") != want:
                                raise RuntimeError(name + ": wrong SHA-256")
                        results.setdefault(name, []).append((SIZE_MB / secs, SIZE_MB / (secs + fl)))
                        print(f"{rnd} {name:<28} {SIZE_MB / secs:5.0f} MiB/s   flush {fl:.2f} s", flush=True)
            finally:
                seeder.kill()
                seeder.wait()
    finally:
        tracker.kill()
    for name, v in results.items():
        a, b = zip(*v)
        print(f"{name:<28} median {statistics.median(a):4.0f} ({min(a):.0f}-{max(a):.0f})   "
              f"with flush {statistics.median(b):4.0f} ({min(b):.0f}-{max(b):.0f})")


if __name__ == "__main__":
    main()
