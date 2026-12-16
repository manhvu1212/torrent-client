"""Why is uTP slow? One seeder, one sink. The sink stores nothing unless a case says --io pread.

  python bench/utp_probe.py docker "<name>: <options>" ...
  python bench/utp_probe.py native "<name>: <options>" ...

Each case gives the options for BOTH sides ("seed|get" splits them), for example
  "default:"   "utp only: --transport utp"   "big buffers: --set recv_socket_buffer_size=4194304"
docker: two containers on the bench bridge (run `bench.py setup` first). native: build/win tc.exe on 127.0.0.1.
"""
import json
import pathlib
import subprocess
import sys
import tempfile
import time
import os

import bench as b
import smoke_native as n

ROUNDS, LIMIT = int(os.environ.get("ROUNDS", 3)), 60
TC = pathlib.Path(__file__).parent.parent / "build/win/Release/tc.exe"


def events(text):
    return {e["event"]: e for e in (json.loads(x) for x in text.splitlines() if x.startswith("{"))}


def docker_case(seed_opts, get_opts):
    b.remove_run_containers()
    b.http(f"{b.HELPER_URL}/reset")
    for name, cpus, args in (("seed", b.OTHER_CPUS, ["seed", "/payload/v1.torrent", "/payload", *seed_opts]),
                             ("get", b.SUBJECT_CPUS, ["get", "/payload/v1.torrent", "/tmp", "--io", "disabled", *get_opts])):
        b.docker("run", "-d", "--name", f"tcb-run-{name}", "--network", b.NET, "--cpuset-cpus", cpus,
                 "-v", f"{b.PAYLOAD}:/payload:ro", os.environ.get("IMAGE", "tc-spike"), "tc", *args, "--stats", "--port", "7000")
        if name == "seed":
            b.wait_for("seeder", lambda: b.swarm_size("v1") >= 1)
    subprocess.run(["docker", "wait", "tcb-run-get"], capture_output=True, timeout=LIMIT)
    time.sleep(0.5)  # the seeder prints its counters just after the last byte
    out = events(b.docker("logs", "tcb-run-get")), events(b.docker("logs", "tcb-run-seed"))
    b.remove_run_containers()
    return out


def native_case(ctx, seed_opts, get_opts):
    n.get("/reset")
    out = tempfile.mkdtemp(dir=ctx["tmp"])
    common = ["--stats", "--bind", "127.0.0.1"]
    seeder = subprocess.Popen([str(TC), "seed", ctx["torrent"], ctx["src"], *common, "--port", "18002", *seed_opts],
                              stdout=subprocess.PIPE, text=True)
    try:
        n.wait_until(lambda: int(n.get("/count?hash=" + ctx["hash"])) >= 1, "seeder")
        r = subprocess.run([str(TC), "get", ctx["torrent"], out, *common, "--port", "18003",
                            "--io", "disabled", *get_opts], capture_output=True, text=True, timeout=LIMIT)
    finally:
        seeder.terminate()
    return events(r.stdout), events(seeder.stdout.read())


def main():
    mode, cases = sys.argv[1], sys.argv[2:]
    b.transport = "see case"
    tracker, ctx = None, {}
    tmp = tempfile.TemporaryDirectory(prefix="tc-utp-")
    if mode == "docker":
        b.start_helper()
        size_mb = b.meta()["size"] / 2**20
    else:
        size_mb = 512
        src = pathlib.Path(tmp.name) / "src"
        src.mkdir()
        with open(src / "data.bin", "wb") as f:
            for _ in range(size_mb):
                f.write(os.urandom(2**20))
        tracker = subprocess.Popen([sys.executable, str(pathlib.Path(__file__).with_name("helper.py")), "127.0.0.1", "18001"])
        n.wait_until(lambda: n.get("/reset") == "ok", "tracker")
        torrent = str(pathlib.Path(tmp.name) / "a.torrent")
        made = json.loads(subprocess.run([str(TC), "make", "v1", str(src / "data.bin"), torrent, n.TRACKER + "/announce"],
                                         capture_output=True, text=True, check=True).stdout)
        ctx = {"torrent": torrent, "src": str(src), "hash": n.info_hash(made["magnet"]), "tmp": tmp.name}
    try:
        for rnd in range(ROUNDS):
            for case in cases:
                name, _, opts = case.partition(":")
                seed, _, get = opts.partition("|")
                seed, get = seed.split(), (get or seed).split()
                row = {"mode": mode, "case": name, "round": rnd}
                try:
                    g, s = docker_case(seed, get) if mode == "docker" else native_case(ctx, seed, get)
                    row |= {"mib_s": round(size_mb / g["done"]["seconds"]), "tcp_mb": g["transport"]["tcp_mb"],
                            "utp_mb": g["transport"]["utp_mb"]}
                    row["seed_utp"] = {k: v for k, v in s.get("utp_stats", {}).items() if k != "event"}
                except subprocess.TimeoutExpired:
                    row["mib_s"] = f"<{size_mb / LIMIT:.0f}"
                b.record("utp", row)
    finally:
        b.remove_run_containers()
        if tracker:
            tracker.terminate()
            tracker.wait()
        tmp.cleanup()


if __name__ == "__main__":
    main()
