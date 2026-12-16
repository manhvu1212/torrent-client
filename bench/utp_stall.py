"""A/B test for the uTP stall: python bench/utp_stall.py <rounds> <tc A> <tc B>   (native, 127.0.0.1, 512 MB)

"stall" means no byte arrived during the last 5 s before the 25 s limit; "slow" means it was still moving.
"""
import json
import os
import pathlib
import statistics
import subprocess
import sys
import tempfile

import smoke_native as n

BUF = "--set recv_socket_buffer_size=4194304 --set send_socket_buffer_size=4194304".split()
CONFIGS = {"default": [], "buffers": BUF}
# Extra cases from the environment: QUEUES="65536 1048576" limits the disk queue, which makes the receiver stop reading.
for q in os.environ.get("QUEUES", "").split():
    CONFIGS[f"buffers, disk queue {q}"] = [*BUF, "--set", f"max_queued_disk_bytes={q}"]
if os.environ.get("ONLY_QUEUES"):
    CONFIGS = {k: v for k, v in CONFIGS.items() if "queue" in k}


def once(tc, d, magnet, opts):
    n.get("/reset")
    common = ["--bind", "127.0.0.1", "--transport", "utp", *opts]
    seeder = subprocess.Popen([tc, "seed", str(d / "a.torrent"), str(d / "src"), *common, "--port", "18002"],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    log = d / "get.log"
    try:
        n.wait_until(lambda: int(n.get("/count?hash=" + n.info_hash(magnet))) >= 1, "seeder")
        with open(log, "w") as out, tempfile.TemporaryDirectory(dir=d) as save:
            get = subprocess.Popen([tc, "get", str(d / "a.torrent"), save, *common, "--port", "18003", "--trace"],
                                   stdout=out, stderr=subprocess.DEVNULL)
            try:
                get.wait(25)
            except subprocess.TimeoutExpired:
                pass
            get.kill()
            get.wait()
    finally:
        seeder.kill()
        seeder.wait()
    rows = [json.loads(x) for x in open(log) if x.endswith("}\n")]
    done = [r for r in rows if r["event"] == "done"]
    if done:
        return round(512 / done[0]["seconds"])
    down = [r["down"] for r in rows if r["event"] == "trace"]
    return "stall" if len(down) > 5 and down[-1] == down[-6] else "slow"


def main():
    rounds, builds = int(sys.argv[1]), {"A": str(pathlib.Path(sys.argv[2]).resolve()), "B": str(pathlib.Path(sys.argv[3]).resolve())}
    results = {(c, k): [] for c in CONFIGS for k in builds}
    tracker = subprocess.Popen([sys.executable, str(pathlib.Path(__file__).with_name("helper.py")), "127.0.0.1", "18001"])
    try:
        n.wait_until(lambda: n.get("/reset") == "ok", "tracker")
        with tempfile.TemporaryDirectory(prefix="tc-stall-") as tmp:
            d = pathlib.Path(tmp)
            (d / "src").mkdir()
            with open(d / "src" / "data.bin", "wb") as f:
                for _ in range(512):
                    f.write(os.urandom(2**20))
            magnet = json.loads(subprocess.run([builds["A"], "make", "v1", str(d / "src/data.bin"), str(d / "a.torrent"),
                                                n.TRACKER + "/announce"], capture_output=True, text=True, check=True).stdout)["magnet"]
            for rnd in range(rounds):
                for config, opts in CONFIGS.items():
                    for k in ("A", "B") if rnd % 2 == 0 else ("B", "A"):
                        results[config, k].append(once(builds[k], d, magnet, opts))
                print(rnd, {f"{c} {k}": v[-1] for (c, k), v in results.items()}, flush=True)
    finally:
        tracker.terminate()
    for (config, k), v in results.items():
        speeds = [x for x in v if isinstance(x, int)]
        print(f"{config:<26} {k}  stall {v.count('stall')}/{len(v)}  slow {v.count('slow')}  "
              f"MiB/s median {statistics.median(speeds) if speeds else '-'} ({min(speeds, default='-')}-{max(speeds, default='-')})")


if __name__ == "__main__":
    main()
