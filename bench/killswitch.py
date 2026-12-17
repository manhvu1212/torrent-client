"""Does torrent-core stay on its network adapter when that adapter disappears?

  python bench/killswitch.py        (needs the images tc-core-test and tc-spike, see docker/)

Two Docker networks play the VPN and the normal connection. A seeder with its tracker is reachable through both, and the
core knows both addresses. The network "VPN" is taken away in the middle of a download and given back later. Meanwhile a
raw socket on the other network records every IP packet that the core sends there.
"""
import json
import subprocess
import sys
import time

LAN, VPN = "tc-ks-lan", "tc-ks-vpn"
TOKEN = "0123456789abcdef0123"
SNIFF = r'''
import socket, struct, sys, collections
lan, me = sys.argv[1:3]
import fcntl
name = next(n for _, n in socket.if_nameindex() if n != "lo" and socket.inet_ntoa(fcntl.ioctl(socket.socket(socket.AF_INET, socket.SOCK_DGRAM), 0x8915, struct.pack("256s", n.encode()))[20:24]) == me)
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.ntohs(0x0800))
s.bind((name, 0))
while True:
    p = s.recv(2048)[14:]
    if socket.inet_ntoa(p[12:16]) == lan:
        h = (p[0] & 15) * 4
        port = struct.unpack("!H", p[h + 2:h + 4])[0] if p[9] in (6, 17) else 0
        if p[9] == 2: port = socket.inet_ntoa(p[h + 12:h + 16])  # the group of an IGMP report
        print({6: "tcp", 17: "udp"}.get(p[9], p[9]), socket.inet_ntoa(p[16:20]), port, flush=True)
'''


def docker(*args, check=True):
    r = subprocess.run(["docker", *args], capture_output=True, text=True)
    if check and r.returncode:
        raise SystemExit(f"docker {' '.join(args)}\n{r.stderr}")
    return r.stdout.strip()


def api(method, path, body=None):
    code = ("import sys,json,urllib.request as u\n"
            f"r=u.Request('http://127.0.0.1:7117/api/v1{path}',sys.argv[1].encode() or None,{{'Authorization':'Bearer {TOKEN}'}},method='{method}')\n"
            "try: print(u.urlopen(r,timeout=10).read().decode())\n"
            "except u.HTTPError as e: print(e.read().decode())")
    out = docker("exec", "ks-core", "python3", "-c", code, "" if body is None else json.dumps(body))
    return json.loads(out) if out else None


def address(container, network):
    return json.loads(docker("inspect", container))[0]["NetworkSettings"]["Networks"][network]["IPAddress"]


def packets():
    return docker("exec", "ks-seed", "cat", "/tmp/seen").splitlines()


def clean():
    docker("rm", "-f", "ks-core", "ks-seed", check=False)
    docker("network", "rm", LAN, VPN, check=False)


def wait(what, predicate, timeout=30):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if v := predicate():
            return v
        time.sleep(0.2)
    raise SystemExit(f"FAILED: {what}")


def run(bound: bool):
    clean()
    docker("network", "create", LAN)
    docker("network", "create", "--internal", VPN)
    docker("run", "-d", "--name", "ks-seed", "--network", LAN, "--entrypoint", "sleep", "tc-core-test", "infinity")
    docker("network", "connect", VPN, "ks-seed")
    docker("run", "-d", "--name", "ks-core", "--network", LAN, "-e", f"TC_TOKEN={TOKEN}", "--entrypoint", "sh", "tc-core-test", "-c",
           "mkdir -p /d; echo '{\"dht\":true,\"lsd\":true,\"port_forwarding\":true,\"webtorrent\":true" + (",\"network_interface\":\"missing\"" if bound else "") +
           "}' > /s.json; exec torrent-core --data-dir /d --listen 127.0.0.1:7117 --settings /s.json")
    lan = address("ks-core", LAN)
    seeds = {n: address("ks-seed", n) for n in (LAN, VPN)}
    docker("exec", "ks-seed", "sh", "-c", "mkdir /src; head -c 209715200 /dev/urandom > /src/f.bin")
    trackers = [f"http://{ip}:6969/announce" for ip in seeds.values()]
    docker("exec", "ks-seed", "tc", "make", "v1", "/src/f.bin", "/f.torrent", trackers[0])
    tiers = "13:announce-listl" + "".join(f"l{len(t)}:{t}e" for t in trackers) + "e"
    docker("exec", "ks-seed", "python3", "-c", "import sys;b=open('/f.torrent','rb').read();u=sys.argv[1].encode();i=b.index(u)+len(u);"
           "open('/f.torrent','wb').write(b[:i]+sys.argv[2].encode()+b[i:])", trackers[0], tiers)
    docker("exec", "-d", "ks-seed", "python3", "/src/bench/helper.py", "0.0.0.0", "6969")
    docker("exec", "-d", "ks-seed", "sh", "-c", f"python3 -c '{SNIFF.replace(chr(39), chr(34))}' {lan} {seeds[LAN]} > /tmp/seen 2>/tmp/err")
    time.sleep(1)
    docker("exec", "-d", "ks-seed", "tc", "seed", "/f.torrent", "/src", "--port", "6881", "--up", "4096")
    time.sleep(2)
    if bound:
        docker("network", "connect", VPN, "ks-core")
        mine = address("ks-core", VPN)
        name = wait("the adapter", lambda: next((i["name"] for i in api("GET", "/interfaces") if mine in i["addresses"]), None))
        print("  adapters:", [(i["name"], i["addresses"]) for i in api("GET", "/interfaces")], "-> bound to", name)
        # Nothing was bound before, so from the first moment on there must be silence on the other network.
        api("PATCH", "/settings", {"network_interface": name})
        wait("the core uses the adapter", lambda: api("GET", "/status")["listen_port"])
    data = docker("exec", "ks-seed", "python3", "-c", "import base64;print(base64.b64encode(open('/f.torrent','rb').read()).decode())")
    tid = api("POST", "/torrents", {"torrent": data})["id"]
    done = lambda: api("GET", f"/torrents/{tid}")["done"]
    wait("the download begins", lambda: done() > 10_000_000, 120)  # the tracker on the other network has to time out first
    if not bound:
        return packets()
    peers = [p["address"] for p in api("GET", f"/torrents/{tid}/peers") if p["downloaded"]]
    print("  downloading from", peers)
    assert all(p.startswith(seeds[VPN] + ":") for p in peers), peers

    docker("network", "disconnect", VPN, "ks-core")
    before = wait("the core notices", lambda: (s := api("GET", "/status"))["offline"] and s)
    stopped = done()
    print("  adapter removed; status", {k: before[k] for k in ("offline", "listen_port")}, "state", api("GET", f"/torrents/{tid}")["state"])
    print("  reading an address:", api("POST", "/inspect", {"url": trackers[0]}))
    api("POST", f"/torrents/{tid}/reannounce")
    time.sleep(15)
    api("POST", f"/torrents/{tid}/reannounce")
    time.sleep(5)
    assert done() - stopped < 5_000_000, "the download went on without the adapter"

    docker("network", "connect", VPN, "ks-core")
    mine, again = address("ks-core", VPN), [i["name"] for i in api("GET", "/interfaces")]
    print("  adapter is back as", again)
    if name not in again:  # Docker may number it anew; a VPN keeps its name
        raise SystemExit("the adapter came back with another name")
    wait("the download goes on", lambda: done() > stopped + 10_000_000, 60)
    print("  the download goes on; reading through the adapter:", api("POST", "/inspect", {"url": trackers[1].replace("/announce", "/count?hash=00")}))
    return packets()


if __name__ == "__main__":
    print("without network_interface (shows that the recorder works):")
    seen = run(False)
    print(f"  {len(seen)} packets on the other network, for example {sorted(set(seen))[:4]}")
    assert seen, docker("exec", "ks-seed", "cat", "/tmp/err")
    print("bound to the adapter:")
    seen = run(True)
    print(f"  {len(seen)} packets on the other network {sorted(set(seen))[:10]}")
    clean()
    sys.exit(1 if seen else 0)
