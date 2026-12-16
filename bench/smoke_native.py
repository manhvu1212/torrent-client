"""Smoke test of a native tc build (Windows or Linux), all on 127.0.0.1, without Docker.

  python bench/smoke_native.py build/win/Release/tc.exe [size-MB]

Creates a random file, then downloads it as v1 / v2 / hybrid, from the .torrent and from the magnet,
and compares SHA-256. Everything lives in a temporary directory that is removed at the end.
"""
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time
import urllib.request

TRACKER = "http://127.0.0.1:18001"


def sha256(path) -> str:
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def get(path) -> str:
    with urllib.request.urlopen(TRACKER + path, timeout=5) as r:
        return r.read().decode()


def wait_until(check, what, timeout=30):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            if check():
                return
        except OSError:
            pass
        time.sleep(0.1)
    raise TimeoutError(what)


def stop(proc):
    proc.terminate()
    proc.wait(10)


def info_hash(magnet: str) -> str:
    if "urn:btih:" in magnet:
        return magnet.split("urn:btih:")[1][:40]
    return magnet.split("urn:btmh:1220")[1][:40]


def main() -> int:
    tc = str(pathlib.Path(sys.argv[1]).resolve())
    size_mb = int(sys.argv[2]) if len(sys.argv) > 2 else 512
    helper = pathlib.Path(__file__).with_name("helper.py")
    failed = 0
    tracker = subprocess.Popen([sys.executable, str(helper), "127.0.0.1", "18001"])
    try:
        wait_until(lambda: get("/reset") == "ok", "tracker")
        with tempfile.TemporaryDirectory(prefix="tc-smoke-") as d:
            root = pathlib.Path(d)
            src = root / "src"
            src.mkdir()
            data = src / "data.bin"
            with open(data, "wb") as f:
                for _ in range(size_mb):
                    f.write(os.urandom(2**20))
            want = sha256(data)
            for kind in ("v1", "v2", "hybrid"):
                torrent = root / f"{kind}.torrent"
                made = json.loads(subprocess.run([tc, "make", kind, str(data), str(torrent), TRACKER + "/announce"],
                                                 capture_output=True, text=True, check=True).stdout)
                get("/reset")
                seeder = subprocess.Popen([tc, "seed", str(torrent), str(src), "--bind", "127.0.0.1", "--port", "18002"],
                                          stdout=subprocess.DEVNULL)
                try:
                    wait_until(lambda: int(get(f"/count?hash={info_hash(made['magnet'])}")) >= 1, "seeder")
                    for source, what in (("torrent", str(torrent)), ("magnet", made["magnet"])):
                        out = root / f"{kind}-{source}"
                        out.mkdir()
                        r = subprocess.run([tc, "get", what, str(out), "--bind", "127.0.0.1", "--port", "18003",
                                            "--transport", "tcp"], capture_output=True, text=True, timeout=180)
                        ok = r.returncode == 0 and sha256(out / "data.bin") == want
                        failed += not ok
                        secs = json.loads(r.stdout)["seconds"] if r.returncode == 0 else None
                        print(f"{'ok  ' if ok else 'FAIL'} {kind:<6} {source:<7} {secs} s {r.stderr.strip()}", flush=True)
                finally:
                    stop(seeder)
    finally:
        stop(tracker)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
