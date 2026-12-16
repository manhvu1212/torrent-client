"""torrent-core with many torrents: python bench/core_many.py <torrent-core> <tc> [count]   (Windows)

Adds paused magnet links with random hashes through the API, then reports times, memory and CPU.
"""
import http.client
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "core" / "tests"))
import test_core as t  # noqa: E402  (reads the two paths from sys.argv)


def usage(pid):
    out = subprocess.run(["powershell", "-NoProfile", "-Command", f"$p = Get-Process -Id {pid}; $p.PrivateMemorySize64; $p.TotalProcessorTime.Ticks"],
                         capture_output=True, text=True, check=True).stdout.split()
    return int(out[0]) / 2**20, int(out[1]) / 1e7


def main():
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 10000
    with tempfile.TemporaryDirectory(prefix="tc-many-", ignore_cleanup_errors=True) as d:
        core = t.Core(pathlib.Path(d) / "core")
        try:
            link = http.client.HTTPConnection(core.url.removeprefix("http://"))
            auth = {"Authorization": f"Bearer {core.token}"}

            def call(method, path, body=None):
                link.request(method, "/api/v1" + path, body and json.dumps(body), auth)
                r = link.getresponse()
                data = r.read()
                assert r.status < 300, (r.status, data)
                return data

            start = time.perf_counter()
            for i in range(count):
                call("POST", "/torrents", {"magnet": f"magnet:?xt=urn:btih:{os.urandom(20).hex()}&dn=t{i}", "paused": True})
            print(f"add {count}: {time.perf_counter() - start:.1f} s", flush=True)
            for _ in range(3):
                start = time.perf_counter()
                data = call("GET", "/torrents")
                print(f"list: {(time.perf_counter() - start) * 1000:.0f} ms, {len(data) / 1e6:.1f} MB", flush=True)
            time.sleep(5)
            mb, cpu = usage(core.proc.pid)
            time.sleep(20)
            print(f"memory {mb:.0f} MB, idle CPU {(usage(core.proc.pid)[1] - cpu) / 20 * 100:.1f} % of one core", flush=True)
            start = time.perf_counter()
            core.stop()
            print(f"stop {time.perf_counter() - start:.1f} s", flush=True)
            start = time.perf_counter()
            core.start()
            print(f"start {time.perf_counter() - start:.1f} s, {len(core.ok('GET', '/torrents'))} torrents", flush=True)
        finally:
            core.kill()


if __name__ == "__main__":
    main()
