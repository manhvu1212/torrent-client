"""Compare desktop shells that show the same page: python bench/shells.py <rounds> <name>=<exe> ...

Serves spike/shell/ui on 127.0.0.1. Start time runs from process creation until the page has painted its first frames.
Memory is the private working set of the whole process tree (shell + WebView2), read 3 s after the scroll test.
Each shell gets one throw-away start first, so that the rounds measure an existing WebView2 profile.
"""
import json
import pathlib
import queue
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PAGE = (pathlib.Path(__file__).parent.parent / "spike/shell/ui/index.html").read_bytes()
reports = queue.Queue()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def answer(self, body, kind):
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.answer(PAGE if self.path == "/" else b"", "text/html")

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        reports.put((time.perf_counter(), json.loads(body)))
        self.answer(b"", "text/plain")


TREE = r"""
$all = Get-CimInstance Win32_Process | Select-Object ProcessId, ParentProcessId, Name
$ids = @(%d); do { $n = $ids.Count; $ids += @($all | Where-Object { $_.ParentProcessId -in $ids -and $_.ProcessId -notin $ids } | ForEach-Object ProcessId) } while ($ids.Count -gt $n)
$ws = Get-CimInstance Win32_PerfFormattedData_PerfProc_Process | Where-Object { $_.IDProcess -in $ids }
"{0} {1} {2}" -f $ids.Count, ($ws | Measure-Object WorkingSetPrivate -Sum).Sum, ($ws | Where-Object { $_.IDProcess -eq %d }).WorkingSetPrivate
"""


def run(exe, url, data, measure):
    while not reports.empty():
        reports.get()
    start = time.perf_counter()
    p = subprocess.Popen([exe, url, data])
    try:
        at, _ = reports.get(timeout=30)
        row = {"start_ms": round((at - start) * 1000)}
        if measure:
            row |= {k: v for k, v in reports.get(timeout=40)[1].items() if k != "event"}
            time.sleep(3)
            count, total, own = subprocess.run(["powershell", "-NoProfile", "-Command", TREE % (p.pid, p.pid)],
                                               capture_output=True, text=True, check=True).stdout.split()
            row |= {"processes": int(count), "tree_mb": round(int(total) / 2**20), "shell_mb": round(int(own) / 2**20, 1)}
        return row
    finally:
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)
        p.wait()
        time.sleep(1.5)


def main():
    rounds, shells = int(sys.argv[1]), dict(x.split("=", 1) for x in sys.argv[2:])
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url, rows = f"http://127.0.0.1:{server.server_port}/", {n: [] for n in shells}
    with tempfile.TemporaryDirectory(prefix="tc-shell-", ignore_cleanup_errors=True) as tmp:
        for n, exe in shells.items():
            print(n, "first start ever", run(exe, url, f"{tmp}\\{n}", False), flush=True)
        for rnd in range(rounds):
            for n in list(shells) if rnd % 2 == 0 else list(shells)[::-1]:
                rows[n].append(run(shells[n], url, f"{tmp}\\{n}", True))
                print(rnd, n, rows[n][-1], flush=True)
    for n, rs in rows.items():
        print(n, f"exe {pathlib.Path(shells[n]).stat().st_size / 2**20:.1f} MB |",
              "  ".join(f"{k} {statistics.median(r[k] for r in rs):g} ({min(r[k] for r in rs):g}-{max(r[k] for r in rs):g})" for k in rs[0]))


if __name__ == "__main__":
    main()
