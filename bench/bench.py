"""Local swarm bench. Everything runs in Docker; nothing is installed on the host.

  python bench/bench.py setup    [--size-mb 4096]   network, volumes, payload, torrents
  python bench/bench.py protocol                    v1 / v2 / hybrid / magnet, verified by SHA-256
  python bench/bench.py download [--rounds 3]       subject downloads from 2 unlimited seeders
  python bench/bench.py seed     [--rounds 3]       subject seeds to 4 sinks, cold page cache
  python bench/bench.py stream   [--rounds 3]       time to get the window at 50 % from slow seeders
  python bench/bench.py clean                       remove everything this script created

Results are appended to bench/results/<command>.jsonl.
"""
import argparse
import json
import pathlib
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
import uuid

NET, PAYLOAD, OUT, HELPER = "tcb-net", "tcb-payload", "tcb-out", "tcb-helper"
QBT = {"qbt-lt2": "qbittorrentofficial/qbittorrent-nox:5.3.1-1",
       "qbt-lt1": "qbittorrentofficial/qbittorrent-nox:5.3.1-lt1-1"}
TC = {"tc-pread": "pread", "tc-mmap": "mmap"}
SUBJECTS = [*TC, "core", *QBT]
CORE_URL, CORE_TOKEN = "http://127.0.0.1:18081/api/v1", "bench-only-token-0001"
SUBJECT_CPUS, OTHER_CPUS = "0-5", "6-13"
BT_PROTOCOL = {"both": "Both", "tcp": "TCP", "utp": "UTP"}
transport = "both"
HELPER_URL, QBT_URL = "http://127.0.0.1:18000", "http://127.0.0.1:18080"
TRACKER = f"http://{HELPER}:8000/announce"
RESULTS = pathlib.Path(__file__).parent / "results"

QBT_CONF = r"""[BitTorrent]
Session\DHTEnabled=false
Session\LSDEnabled=false
Session\PeXEnabled=false
Session\RefreshInterval=100
Session\BTProtocol=@PROTO@

[LegalNotice]
Accepted=true

[Preferences]
WebUI\AuthSubnetWhitelist=0.0.0.0/0
WebUI\AuthSubnetWhitelistEnabled=true
WebUI\CSRFProtection=false
WebUI\HostHeaderValidation=false
WebUI\Port=8080
"""


def docker(*args, check=True) -> str:
    r = subprocess.run(["docker", *args], capture_output=True, text=True, encoding="utf-8")
    if check and r.returncode:
        raise RuntimeError(f"docker {' '.join(args[:4])}...: {r.stderr.strip() or r.stdout.strip()}")
    return r.stdout.strip()


def http(url, data=None, headers=None, timeout=30) -> str:
    with urllib.request.urlopen(urllib.request.Request(url, data, headers or {}), timeout=timeout) as r:
        return r.read().decode()


def wait_for(what, predicate, timeout=60, step=0.1):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            if value := predicate():
                return value
        except OSError:
            pass
        time.sleep(step)
    raise TimeoutError(what)


def rm(*names):
    docker("rm", "-f", "-v", *names, check=False)


def remove_run_containers():
    if names := docker("ps", "-aq", "--filter", "name=^tcb-run-").split():
        rm(*names)


def fresh_out():
    docker("volume", "rm", "-f", OUT, check=False)
    docker("volume", "create", OUT)


def helper_exec(code: str) -> str:
    return docker("exec", HELPER, "python3", "-c", code)


def drop_cache():
    helper_exec("import os\nfd=os.open('/payload/data.bin',os.O_RDONLY)\nos.fsync(fd)\n"
                "os.posix_fadvise(fd,0,0,os.POSIX_FADV_DONTNEED)")


def start_helper():
    rm(HELPER)
    docker("run", "-d", "--name", HELPER, "--network", NET, "--cpuset-cpus", "14-15", "--cgroupns=host",
           "-v", "/sys/fs/cgroup:/cg:ro", "-v", f"{PAYLOAD}:/payload", "-p", "127.0.0.1:18000:8000",
           "tc-spike", "python3", "/opt/helper.py")
    wait_for("helper", lambda: http(f"{HELPER_URL}/reset") == "ok")


def meta() -> dict:
    return json.loads(helper_exec("print(open('/payload/meta.json').read())"))


def tc_run(name, cpus, *args, out=False) -> str:
    vols = ["-v", f"{PAYLOAD}:/payload:ro"] + (["-v", f"{OUT}:/out"] if out else [])
    return docker("run", "-d", "--name", f"tcb-run-{name}", "--network", NET, "--cpuset-cpus", cpus,
                  *vols, "tc-spike", "tc", *args, "--transport", transport)


def swarm_size(kind) -> int:
    return int(http(f"{HELPER_URL}/count?hash={meta()[kind]['hash']}"))


def start_seeders(kind, n=2, up_kib=0):
    for i in range(n):
        tc_run(f"seed{i}", OTHER_CPUS, "seed", f"/payload/{kind}.torrent", "/payload", "--up", str(up_kib))
    wait_for("seeders on tracker", lambda: swarm_size(kind) >= n)


def done_line(name, timeout) -> dict:
    def check():
        for line in docker("logs", f"tcb-run-{name}", check=False).splitlines():
            if '"done"' in line:
                return json.loads(line)
        if docker("inspect", "-f", "{{.State.Running}}", f"tcb-run-{name}") != "true":
            log = subprocess.run(["docker", "logs", f"tcb-run-{name}"], capture_output=True, text=True)
            raise RuntimeError(f"{name} exited early: {log.stdout}{log.stderr}")
    return wait_for(f"{name} done", check, timeout)


class Qbt:
    """qBittorrent-nox with default settings, except a closed swarm and no WebUI login."""

    def __init__(self, image):
        self.name = "tcb-run-qbt"
        self.cid = docker("create", "--name", self.name, "--network", NET, "--cpuset-cpus", SUBJECT_CPUS,
                          "-e", "QBT_LEGAL_NOTICE=confirm", "-e", "QBT_WEBUI_PORT=8080", "-e", "PUID=0", "-e", "PGID=0",
                          "-v", f"{PAYLOAD}:/payload:ro", "-v", f"{OUT}:/out", "-p", "127.0.0.1:18080:8080", image)
        with tempfile.TemporaryDirectory() as d:
            conf = pathlib.Path(d) / "qBittorrent/config/qBittorrent.conf"
            conf.parent.mkdir(parents=True)
            conf.write_text(QBT_CONF.replace("@PROTO@", BT_PROTOCOL[transport]), newline="\n")
            docker("cp", f"{d}/.", f"{self.name}:/config")
        docker("start", self.name)
        self.version = wait_for("qBittorrent WebUI", lambda: http(f"{QBT_URL}/api/v2/app/version"))
        self.libtorrent = json.loads(http(f"{QBT_URL}/api/v2/app/buildInfo"))["libtorrent"]

    def add(self, kind, save, seed=False, sequential=False):
        boundary = uuid.uuid4().hex
        fields = {"savepath": save, "skip_checking": str(seed).lower(), "autoTMM": "false",
                  "sequentialDownload": str(sequential).lower()}
        body = b"".join(f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode()
                        for k, v in fields.items())
        torrent = subprocess.run(["docker", "exec", HELPER, "cat", f"/payload/{kind}.torrent"],
                                 capture_output=True, check=True).stdout
        body += (f'--{boundary}\r\nContent-Disposition: form-data; name="torrents"; filename="t.torrent"\r\n'
                 "Content-Type: application/x-bittorrent\r\n\r\n").encode() + torrent + f"\r\n--{boundary}--\r\n".encode()
        start = time.monotonic()
        http(f"{QBT_URL}/api/v2/torrents/add", body, {"Content-Type": f"multipart/form-data; boundary={boundary}"})
        return start

    def info(self):
        rows = json.loads(http(f"{QBT_URL}/api/v2/torrents/info"))
        return rows[0] if rows else None

    def wait_complete(self, start, timeout):
        def check():
            row = self.info()
            if row and row["state"] in ("error", "missingFiles"):
                raise RuntimeError(f"qBittorrent state {row['state']}")
            return row and row["progress"] == 1
        wait_for("qBittorrent download", check, timeout, 0.05)
        return time.monotonic() - start


class CoreClient:
    """torrent-core with default settings, except a closed swarm."""

    def __init__(self):
        self.name = "tcb-run-core"
        self.cid = docker("create", "--name", self.name, "--network", NET, "--cpuset-cpus", SUBJECT_CPUS, "--user", "0",
                          "-e", f"TC_TOKEN={CORE_TOKEN}", "-v", f"{PAYLOAD}:/payload:ro", "-v", f"{OUT}:/out",
                          "-p", "127.0.0.1:18081:7117", "tc-core", "--settings", "/etc/bench.json")
        with tempfile.TemporaryDirectory() as d:
            conf = pathlib.Path(d) / "bench.json"
            conf.write_text(json.dumps({"dht": False, "lsd": False, "pex": False, "port_forwarding": False, "utp": transport != "tcp"}))
            docker("cp", str(conf), f"{self.name}:/etc/bench.json")
        docker("start", self.name)
        wait_for("core", lambda: self.call("/status"))

    def call(self, path, body=None):
        return json.loads(http(CORE_URL + path, json.dumps(body).encode() if body else None, {"Authorization": f"Bearer {CORE_TOKEN}"}))

    def add(self, kind, save, seed=False):
        torrent = subprocess.run(["docker", "exec", HELPER, "base64", "-w0", f"/payload/{kind}.torrent"], capture_output=True, check=True, text=True).stdout
        start = time.monotonic()
        self.call("/torrents", {"torrent": torrent, "save_path": save})
        if seed:  # it checks the data first
            wait_for("core check", lambda: self.call("/torrents")[0]["state"] == "seeding", 300)
        return start

    def wait_complete(self, start, timeout):
        wait_for("core download", lambda: self.call("/torrents/1")["progress"] == 1, timeout, 0.05)
        return time.monotonic() - start


def sample_start(cid):
    http(f"{HELPER_URL}/start?cid={cid}")


def sample_stop() -> dict:
    return json.loads(http(f"{HELPER_URL}/stop"))


def record(cmd, row):
    RESULTS.mkdir(exist_ok=True)
    row = {"at": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "transport": transport, **row}
    with open(RESULTS / f"{cmd}.jsonl", "a", encoding="utf-8") as f:
        f.write(json.dumps(row) + "\n")
    print(json.dumps(row), flush=True)


def reset():
    remove_run_containers()
    fresh_out()
    http(f"{HELPER_URL}/reset")


def out_sha() -> str:
    return docker("run", "--rm", "-v", f"{OUT}:/out:ro", "tc-spike", "sha256sum", "/out/data.bin").split()[0]


# ---- commands -------------------------------------------------------------------------------

def cmd_setup(a):
    docker("network", "create", NET, check=False)
    docker("volume", "create", PAYLOAD)
    start_helper()
    docker("exec", HELPER, "sh", "-c", f"head -c {a.size_mb}M /dev/urandom > /payload/data.bin")
    info = {"size": a.size_mb * 2**20,
            "sha256": docker("exec", HELPER, "sha256sum", "/payload/data.bin").split()[0]}
    for kind in ("v1", "v2", "hybrid"):
        t = json.loads(docker("exec", HELPER, "tc", "make", kind, "/payload/data.bin",
                              f"/payload/{kind}.torrent", TRACKER))
        xt = urllib.parse.parse_qs(t["magnet"].split("?", 1)[1])["xt"]
        v1 = next((x[9:] for x in xt if x.startswith("urn:btih:")), None)
        v2 = next((x[13:53] for x in xt if x.startswith("urn:btmh:1220")), None)
        info[kind] = {**t, "hash": v1 or v2}
    docker("exec", HELPER, "python3", "-c",
           f"open('/payload/meta.json','w').write({json.dumps(json.dumps(info))})")
    print(json.dumps(info, indent=1))


def cmd_protocol(a):
    m = meta()
    for kind in ("v1", "v2", "hybrid"):
        for source in ("torrent", "magnet"):
            reset()
            start_seeders(kind)
            src = m[kind]["magnet"] if source == "magnet" else f"/payload/{kind}.torrent"
            tc_run("get", SUBJECT_CPUS, "get", src, "/out", out=True)
            r = done_line("get", a.timeout)
            record("protocol", {"subject": "tc", "kind": kind, "source": source, "sha_ok": out_sha() == m["sha256"], **r})
        for name, image in QBT.items():
            reset()
            start_seeders(kind)
            q = Qbt(image)
            row = {"subject": name, "libtorrent": q.libtorrent, "kind": kind, "source": "torrent"}
            try:
                q.wait_complete(q.add(kind, "/out"), a.timeout)
                record("protocol", {**row, "sha_ok": out_sha() == m["sha256"]})
            except (TimeoutError, OSError) as e:
                record("protocol", {**row, "sha_ok": False, "error": str(e)})


def cmd_download(a):
    size = meta()["size"]
    for rnd in range(a.rounds):
        # Rotate the order so that no subject always runs first.
        for name in SUBJECTS[rnd % len(SUBJECTS):] + SUBJECTS[:rnd % len(SUBJECTS)]:
            reset()
            start_seeders(a.kind)
            if name in TC:
                cid = tc_run("get", SUBJECT_CPUS, "get", f"/payload/{a.kind}.torrent", "/out",
                             "--io", TC[name], "--linger", out=True)
                sample_start(cid)
                secs = done_line("get", a.timeout)["seconds"]
            else:
                q = CoreClient() if name == "core" else Qbt(QBT[name])
                sample_start(q.cid)
                secs = q.wait_complete(q.add(a.kind, "/out"), a.timeout)
            record("download", {"subject": name, "kind": a.kind, "round": rnd, "seconds": round(secs, 2),
                                "mb_s": round(size / 2**20 / secs), **sample_stop()})
    summary("download")


def cmd_seed(a):
    size, leechers = meta()["size"], 4
    for rnd in range(a.rounds):
        for name in SUBJECTS[rnd % len(SUBJECTS):] + SUBJECTS[:rnd % len(SUBJECTS)]:
            reset()
            if name in TC:
                cid = tc_run("seed", SUBJECT_CPUS, "seed", f"/payload/{a.kind}.torrent", "/payload", "--io", TC[name])
            else:
                q = CoreClient() if name == "core" else Qbt(QBT[name])
                q.add(a.kind, "/payload", seed=True)
                cid = q.cid
            wait_for("subject on tracker", lambda: swarm_size(a.kind) >= 1)
            drop_cache()
            sample_start(cid)
            start = time.monotonic()
            for i in range(leechers):
                tc_run(f"sink{i}", OTHER_CPUS, "get", f"/payload/{a.kind}.torrent", "/tmp",
                       "--io", "disabled", "--linger")
            leaked = sum(done_line(f"sink{i}", a.timeout)["uploaded"] for i in range(leechers))
            secs = time.monotonic() - start
            if leaked > size * leechers / 100:
                raise RuntimeError(f"sinks served each other {leaked} bytes; the run is invalid")
            record("seed", {"subject": name, "kind": a.kind, "round": rnd, "seconds": round(secs, 2),
                            "mb_s": round(leechers * size / 2**20 / secs), **sample_stop()})
    summary("seed")


def cmd_stream(a):
    modes = {"rarest-first": [], "sequential": ["--sequential"], "deadline": ["--deadline"]}
    for rnd in range(a.rounds):
        for name, flags in modes.items():
            reset()
            start_seeders(a.kind, n=2, up_kib=a.up_kib)
            tc_run("get", SUBJECT_CPUS, "get", f"/payload/{a.kind}.torrent", "/out", "--watch-pct", "50",
                   "--window", "8", "--seek-after", "3", "--linger", *flags, out=True)
            r = done_line("get", a.timeout)
            if r["bytes"] / r["seconds"] > 1.5 * 2 * a.up_kib * 1024:
                raise RuntimeError("the seeders' upload limit is not applied; the run is invalid")
            record("stream", {"subject": name, "kind": a.kind, "round": rnd, "seeders_kib_s": 2 * a.up_kib,
                              "seek_s": r["window_s"],
                              "mib_s": round(r["bytes"] / 2**20 / r["seconds"], 1)})
    summary("stream")


def summary(cmd):
    rows = [json.loads(x) for x in open(RESULTS / f"{cmd}.jsonl", encoding="utf-8")]
    print(f"\n{cmd}: median (min-max), all recorded runs")
    for s, proto in dict.fromkeys((r["subject"], r["transport"]) for r in rows):
        mine = [r for r in rows if (r["subject"], r["transport"]) == (s, proto)]
        cells = []
        for k in ("mb_s", "cpu_s", "anon_peak_mb", "seek_s", "mib_s", "seconds"):
            if v := [r[k] for r in mine if k in r]:
                cells.append(f"{k}={statistics.median(v):g} ({min(v):g}-{max(v):g})")
        print(f"  {s:<13} {proto:<4} n={len(mine)}  " + "  ".join(cells))


def cmd_clean(_):
    remove_run_containers()
    rm(HELPER)
    docker("volume", "rm", "-f", OUT, PAYLOAD, check=False)
    docker("network", "rm", NET, check=False)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("cmd", choices=["setup", "protocol", "download", "seed", "stream", "clean"])
    p.add_argument("--size-mb", type=int, default=4096)
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--kind", choices=["v1", "v2", "hybrid"], default="v1")
    p.add_argument("--up-kib", type=int, default=20480, help="stream: upload limit per seeder")
    p.add_argument("--transport", choices=list(BT_PROTOCOL), default="both")
    p.add_argument("--timeout", type=int, default=600)
    a = p.parse_args()
    global transport
    transport = a.transport
    if a.cmd not in ("setup", "clean"):
        start_helper()
    try:
        globals()[f"cmd_{a.cmd}"](a)
    finally:
        if a.cmd != "clean":
            remove_run_containers()


if __name__ == "__main__":
    sys.exit(main())
