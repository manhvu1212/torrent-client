"""Runs inside Windows Sandbox: compares an installed uTorrent with tc.exe on the same local swarm.

  python sandbox_run.py <size-MB> <rounds>

Both are timed from the seeder: from the first payload byte it sends until it has sent the whole file.
The tracker is no use for that, because uTorrent reports completion up to a minute late.
Every run uses its own random file, because uTorrent asks questions when a torrent is added twice.
"""
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import threading
import time
import urllib.request

HERE = pathlib.Path(__file__).parent
TC, UT = str(HERE / "tc.exe"), os.path.expandvars(r"%APPDATA%\uTorrent\uTorrent.exe")
ROOT = pathlib.Path("C:/t")
# Two addresses on the sandbox network card, so that the seeder and the client do not share one.
IP, SEED_IP = "10.99.0.1", "10.99.0.2"
TRACKER = f"http://{IP}:18001"


def get(path):
    with urllib.request.urlopen(TRACKER + path, timeout=5) as r:
        return r.read().decode()


def wait_until(check, timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            if check():
                return True
        except OSError:
            pass
        time.sleep(0.1)
    return False


def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def proc(name):
    """CPU seconds, private MB and peak working set MB of all processes with that name."""
    out = subprocess.run(["powershell", "-NoProfile", "-Command",
                          f"Get-Process {name} -ErrorAction SilentlyContinue | ForEach-Object "
                          "{ '{0} {1} {2}' -f $_.TotalProcessorTime.Ticks,$_.PrivateMemorySize64,$_.PeakWorkingSet64 }"],
                         capture_output=True, text=True).stdout.split("\n")
    rows = [list(map(int, x.split())) for x in out if x.strip()]
    t = [sum(c) for c in zip(*rows)] or [0, 0, 0]
    return t[0] / 1e7, t[1] / 2**20, t[2] / 2**20


def restart_utorrent():
    """Start uTorrent with an empty list, so that nothing from the previous run (peers, seeding) leaks into the next."""
    subprocess.run(["taskkill", "/F", "/IM", "uTorrent.exe"], capture_output=True)
    time.sleep(2)
    for f in pathlib.Path(UT).parent.glob("*"):
        if f.name.startswith("resume.dat") or f.suffix == ".torrent":
            f.unlink()
    subprocess.Popen([UT])
    time.sleep(15)
    # It opens its news page at every start; a browser would compete for the CPU.
    subprocess.run(["taskkill", "/F", "/IM", "msedge.exe"], capture_output=True)


ports = iter(range(20001, 30000))


def run(client, kind, rnd, size_mb, transport):
    d = ROOT / f"{client}-{kind}-{transport}-{rnd}"
    (d / "src").mkdir(parents=True)
    (d / "out").mkdir()
    f = d / "src" / f"{d.name}.bin"
    with open(f, "wb") as h:
        for _ in range(size_mb):
            h.write(os.urandom(2**20))
    made = json.loads(subprocess.run([TC, "make", kind, str(f), str(d / "a.torrent"), TRACKER + "/announce"],
                                     capture_output=True, text=True, check=True).stdout)
    m = made["magnet"]
    ih = m.split("urn:btih:")[1][:40] if "urn:btih:" in m else m.split("urn:btmh:1220")[1][:40]
    if client == "utorrent":
        restart_utorrent()
    seed = subprocess.Popen([TC, "seed", str(d / "a.torrent"), str(d / "src"), "--bind", SEED_IP, "--port", str(next(ports)),
                             "--transport", transport], stdout=subprocess.PIPE, text=True, stderr=subprocess.DEVNULL)
    at = {}

    def watch():
        for line in seed.stdout:
            at.setdefault(json.loads(line)["event"], time.monotonic())

    threading.Thread(target=watch, daemon=True).start()
    tc = None
    try:
        assert wait_until(lambda: get(f"/seeders?hash={ih}") == "1", 30), "seeder did not announce"
        cpu0 = proc("uTorrent")[0] if client == "utorrent" else 0
        start = time.monotonic()
        if client == "utorrent":
            subprocess.Popen([UT, "/DIRECTORY", str(d / "out"), str(d / "a.torrent")])
        else:
            tc = subprocess.Popen([TC, "get", str(d / "a.torrent"), str(d / "out"), "--bind", IP, "--port", str(next(ports)),
                                   "--transport", transport, "--linger"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        done = wait_until(lambda: "sent_all" in at, 90)
        secs = at["sent_all"] - at["first_upload"] if done else None
        # The tc row must not include the seeder, which is also tc.exe; read it by id instead.
        if client == "utorrent":
            cpu, private, peak = proc("uTorrent")
        else:
            cpu, private, peak = proc(f"-Id {tc.pid}")
        got = d / "out" / f.name
        want = sha(f)
        ok = done and wait_until(lambda: got.exists() and sha(got) == want, 60)
        row = {"client": client, "kind": kind, "transport": transport, "round": rnd, "done": done, "sha_ok": ok,
               "connect_s": round(at["first_upload"] - start, 2) if "first_upload" in at else None,
               "transfer_s": round(secs, 2) if secs else None, "mib_s": round(size_mb / secs) if secs else None,
               "cpu_s": round(cpu - cpu0, 2), "private_mb": round(private), "peak_ws_mb": round(peak)}
        print(json.dumps(row), flush=True)
        with open(HERE / "sandbox.jsonl", "a") as o:
            o.write(json.dumps(row) + "\n")
    finally:
        for p in (tc, seed):
            if p:
                p.terminate()


def main():
    size, rounds = int(sys.argv[1]), int(sys.argv[2])
    tracker = subprocess.Popen([sys.executable, str(HERE / "helper.py"), "0.0.0.0", "18001", "meet"])
    try:
        assert wait_until(lambda: get("/reset") == "ok", 20), "tracker"
        for rnd in range(rounds):
            for client in ("utorrent", "tc") if rnd % 2 == 0 else ("tc", "utorrent"):
                run(client, "v1", rnd, size, "tcp")
        run("utorrent", "v1", 0, size, "both")
        run("tc", "v1", 0, size, "both")
        run("utorrent", "hybrid", 0, size, "tcp")
        run("tc", "hybrid", 0, size, "tcp")
        run("utorrent", "v2", 0, 64, "tcp")
        run("tc", "v2", 0, 64, "tcp")
    finally:
        tracker.terminate()


main()
