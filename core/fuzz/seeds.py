"""Writes the first inputs and the dictionaries of the fuzz targets: python seeds.py <openapi.json> <output directory>"""
import base64
import hashlib
import json
import pathlib
import re
import sys

doc, out = json.loads(pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")), pathlib.Path(sys.argv[2])


def bencode(v) -> bytes:
    if isinstance(v, int):
        return b"i%de" % v
    if isinstance(v, str):
        v = v.encode()
    if isinstance(v, bytes):
        return b"%d:%s" % (len(v), v)
    if isinstance(v, list):
        return b"l" + b"".join(map(bencode, v)) + b"e"
    return b"d" + b"".join(bencode(k) + bencode(v[k]) for k in sorted(v)) + b"e"


def seed(target: str, *inputs):
    folder = out / target
    folder.mkdir(parents=True, exist_ok=True)
    for data in inputs:
        data = data.encode() if isinstance(data, str) else data
        (folder / hashlib.sha1(data).hexdigest()).write_bytes(data)


def dictionary(target: str, words):
    quote = lambda w: '"' + "".join(chr(b) if 32 <= b < 127 and b not in b'"\\' else f"\\x{b:02x}" for b in w.encode()) + '"'
    (out / f"{target}.dict").write_text("\n".join(quote(w) for w in dict.fromkeys(words) if 0 < len(w.encode()) < 60) + "\n")


piece = hashlib.sha1(b"x" * 16384).digest()
single = bencode({"announce": "http://127.0.0.1:9/a", "info": {"name": "a.bin", "piece length": 16384, "length": 30000, "pieces": piece * 2}})
multi = bencode({"announce-list": [["udp://127.0.0.1:9"], ["ws://127.0.0.1:9/a"]], "url-list": ["http://127.0.0.1:9/w"], "comment": "ghi chú", "info": {
    "name": "thư mục", "piece length": 16384, "pieces": piece * 2, "private": 1,
    "files": [{"path": ["a", "phim.mkv"], "length": 20000}, {"path": [".pad", "5"], "attr": "p", "length": 5}, {"path": ["b.srt"], "length": 9}]}})
t1, t2 = (base64.b64encode(x).decode() for x in (single, multi))
magnet = "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&dn=T%C3%AAn&tr=http%3A%2F%2F127.0.0.1%3A9&ws=http://127.0.0.1:9/&so=0,2-4&x.pe=127.0.0.1:9"
magnet2 = "magnet:?xt=urn:btmh:1220" + "ab" * 32 + "&dn=%FF%FE"

# ---- feeds ----
rss = """1080p -cam a|b s0?e*\n<?xml version="1.0" encoding="UTF-8"?><rss version="2.0" xmlns:torznab="http://torznab.com/schemas/2015/feed"><channel><title>Kênh</title>
<item><title>Show.S02E05.1080p</title><guid>1</guid><link>http://h/1</link><pubDate>Wed, 16 Dec 2026 09:30:00 +0700</pubDate>
<enclosure url="http://h/1.torrent" type="application/x-bittorrent" length="1"/></item>
<item><title><![CDATA[Daily 2026-12-16]]></title><torznab:attr name="magneturl" value="magnet:?xt=urn:btih:00"/></item></channel></rss>"""
atom = """2x05\n<feed xmlns="http://www.w3.org/2005/Atom"><title>A</title><entry><title>Show 2x05</title><id>7</id><updated>2026-12-16T09:30:00.123+07:00</updated>
<link rel="enclosure" href="http://h/a.torrent"/><link href="http://h/a"/></entry><entry><title>b</title><published>2026-12-16T09:30:00Z</published><link href="magnet:?xt="/></entry></feed>"""
seed("feed", rss, atom)
dictionary("feed", re.findall(r"[\w:]+|[^\w\s]", rss + atom) + ["<!DOCTYPE", "<!ENTITY", "&#x0;", "&amp;", "]]>", "encoding=\"UTF-16\"", "S1E1", "T1:1:1"])

# ---- block lists ----
seed("ip_list", "# x\n1.2.3.4\n1.2.3.0/24\n10.0.0.1 - 10.0.0.9\n001.002.003.000 - 001.002.003.009 , 100 , text\nname:1.2.3.0-1.2.3.9\n2001:db8::/32\n2001:db8::1 - 2001:db8::9\n1.2.3.4 , 200 , ok\n")
dictionary("ip_list", ["0.0.0.0", "255.255.255.255", "::", "/0", "/128", "/32", " - ", " , ", "127", "128", "::ffff:", "fe80::1%1", "\r\n", "#", "//"])


# ---- the two APIs ----
def call(method, path, body=""):
    return f"{method} /api/{path}\n" + (body if isinstance(body, str) else json.dumps(body))


join = "\1".join
add1, add2 = call("POST", "v1/torrents", {"torrent": t1, "paused": True}), call("POST", "v1/torrents", {"torrent": t2, "label": "nhãn", "file_priorities": [0, 1, 7]})
addm = call("POST", "v1/torrents", {"magnet": magnet, "sequential": True})
reads = [call("GET", "v1/" + p) for p in ("torrents", "torrents/#", "torrents/#/files", "torrents/#/pieces", "torrents/#/peers", "torrents/#/trackers")]
settings = {k: ([{"path": "/tmp", "save_path": "/tmp/x", "label": "l", "keep_folders": True}] if v.get("type") == "array" else False if v.get("type") == "boolean" else v["minimum"] if "minimum" in v else v["enum"][0] if "enum" in v else "") for k, v in
            doc["components"]["schemas"]["SettingsPatch"]["properties"].items()}
seed("api", join([add1, *reads]), join([add2, *reads]), join([addm, *reads]), join([call("POST", "v1/torrents", {"magnet": magnet2}), *reads]),
     join([add1, call("PATCH", "v1/torrents/#", {"paused": False, "sequential": True, "super_seeding": True, "download_limit": 1, "upload_limit": 2, "queue": "top",
                                                 "label": "x", "seed_ratio_limit": 5, "seed_time_limit": -1, "save_path": "/tmp/moved"}),
           call("POST", "v1/torrents/#/recheck"), call("POST", "v1/torrents/#/reannounce"), call("DELETE", "v1/torrents/#?delete_files=true")]),
     join([add2, call("PATCH", "v1/torrents/#/files", {"priorities": {"0": 0, "2": 7}}), call("POST", "v1/torrents/#/files/0/play"), call("POST", "v1/torrents/#/files/1/play")]),
     *[join([call("POST", "v1/inspect", {k: v})]) for k, v in (("torrent", t2), ("magnet", magnet), ("url", "http://127.0.0.1:9/x"))],
     join([call("POST", "v1/feeds", {"url": "http://127.0.0.1:9/f"}), call("GET", "v1/feeds"), call("GET", "v1/feeds/1/items"), call("PATCH", "v1/feeds/1", {"url": "https://x"}), call("POST", "v1/feeds/1/refresh")]),
     join([call("PUT", "v1/rules", [{"name": "r", "filter": "a|b -c", "feeds": [1], "label": "l", "save_path": "/tmp/x", "paused": True, "once_per_episode": True, "enabled": False}]),
           call("GET", "v1/rules"), call("POST", "v1/rules/test", {"filter": "x*"})]),
     join([call("POST", "v1/create", {"path": "/src/core/openapi.json", "kind": "v1", "trackers": ["http://t"], "web_seeds": ["http://w"], "comment": "c", "private": True, "piece_size": 16384, "seed": False}), call("GET", "v1/create"), call("DELETE", "v1/create")]),
     join([call("PATCH", "v1/settings", {k: v for k, v in settings.items() if k not in ("download_dir", "schedule", "proxy_type")}), call("GET", "v1/settings")]),
     *[call("PATCH", "v1/settings", {k: v}) for k, v in settings.items()],
     *[join([call("GET", "v1/" + p)]) for p in ("status", "remote", "notices?after=0", "interfaces", "openapi.json")], "GET /\n", "GET /index.html\n",
     *[join([add1, call("GET", "v2/" + p)]) for p in ("torrents/info?filter=all&category=x&sort=name&reverse=true&limit=1&offset=-1&hashes=@", "torrents/properties?hash=@", "torrents/files?hash=@",
                                                     "torrents/trackers?hash=@", "torrents/categories", "app/preferences", "sync/maindata?rid=0", "transfer/info", "app/webapiVersion")],
     join([call("POST", "v2/auth/login", "username=a&password=b"), call("POST", "v2/torrents/createCategory", "category=tv&savePath=sub"),
           call("POST", "v2/torrents/add", "urls=" + magnet.replace("&", "%26").replace("%", "%25", 0) + "&category=tv&stopped=true&ratioLimit=1.5&seedingTimeLimit=-2&dlLimit=5&savepath=rel"),
           call("GET", "v2/torrents/info"), call("POST", "v2/torrents/removeCategories", "categories=tv")]),
     *[join([add2, call("POST", "v2/torrents/" + a, "hashes=@&category=&value=true&limit=3&ratioLimit=2&location=/tmp/y&deleteFiles=true"), call("GET", "v2/torrents/info")])
       for a in ("stop", "start", "delete", "recheck", "topPrio", "bottomPrio", "setCategory", "setShareLimits", "setForceStart", "setLocation", "setDownloadLimit", "toggleSequentialDownload", "setSuperSeeding")],
     join([add2, call("POST", "v2/torrents/filePrio", "hash=@&id=0|2&priority=6"), call("POST", "v2/app/setPreferences", "json=%7B%22dht%22%3Afalse%7D")]),
     b"POST /api/v2/torrents/add\n--b\r\nContent-Disposition: form-data; name=\"torrents\"; filename=\"a.torrent\"\r\nContent-Type: application/x-bittorrent\r\n\r\n" + multi.replace(b"\1", b"\2")
     + b"\r\n--b\r\nContent-Disposition: form-data; name=\"category\"\r\n\r\ntv\r\n--b--\r\n\1GET /api/v2/torrents/info\n")
seed("api", *[join([x, addm, call("GET", f"v2/torrents/info?sort={k}&reverse=true"), "RESTART", call("GET", "v1/torrents"), call("GET", "v2/torrents/categories"), call("GET", "v1/torrents/#/files")])
              for x, k in ((add1, "name"), (add2, "size"), (call("POST", "v1/torrents", {"magnet": magnet2}), "progress"))],
     join([call("POST", "v2/torrents/createCategory", "category=%FF%00&savePath=%FF"), call("PUT", "v1/rules", [{"name": "r", "filter": "x"}]), call("POST", "v1/feeds", {"url": "http://127.0.0.1:9/%FF"}),
           call("PATCH", "v1/settings", {"stun_server": "a:1", "webhook_url": "http://127.0.0.1:9/"}), "RESTART", call("GET", "v2/torrents/categories"), call("GET", "v1/rules"), call("GET", "v1/settings")]),
     join([call("POST", "v1/create", {"path": "/src/core/openapi.json", "seed": True}), call("GET", "v1/create"), call("GET", "v1/torrents")]))
keys = {k for s in doc["components"]["schemas"].values() for k in s.get("properties", {})}
paths = [p.replace("{id}", "#").replace("{feed}", "1").replace("{index}", "0") for p in doc["paths"]]
source = (pathlib.Path(sys.argv[1]).parent / "src" / "qbittorrent.cpp").read_text(encoding="utf-8")
dictionary("api", [f'"{k}":' for k in keys] + paths + re.findall(r'"([\w/]+)"', source) + ["GET ", "POST ", "PATCH ", "PUT ", "DELETE ", "/api/v1", "/api/v2/", "true", "false", "null", "-1", "9223372036854775807",
                                                                                              "1e309", "\\ud800", "\\u0000", "%00", "%FF", "magnet:?xt=urn:btih:", "&dn=", "&tr=", "&so=", "--b\r\n", "\r\n\r\n", "\1", "\1RESTART\1"])

# ---- connections ----
head = "Host: 127.0.0.1\r\nAuthorization: Bearer TOKEN\r\n"
socket = "GET /api/v1/events HTTP/1.1\r\n" + head + "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: MTIzNDU2Nzg5MDEyMzQ1Ng==\r\nSec-WebSocket-Version: 13\r\n\r\n"
seed("connection", f"GET /api/v1/status HTTP/1.1\r\n{head}\r\n", f"POST /api/v1/inspect HTTP/1.1\r\n{head}Content-Length: 2\r\n\r\n{{}}GET / HTTP/1.1\r\nHost: x\r\n\r\n",
     f"POST /api/v1/inspect HTTP/1.1\r\n{head}Transfer-Encoding: chunked\r\n\r\n2\r\n{{}}\r\n0\r\n\r\n", *[f"GET STREAM HTTP/1.1\r\nHost: x\r\n{h}\r\n" for h in
     ("", "Range: bytes=0-\r\n", "Range: bytes=16380-16390\r\nConnection: close\r\n", "Range: bytes=-5\r\nIf-Range: \"x\"\r\n", "Range: bytes=99999-\r\n")], "HEAD STREAM HTTP/1.0\r\n\r\n",
     socket.encode() + b"\x81\x85\0\0\0\0hello\x89\x80\0\0\0\0\x88\x80\0\0\0\0", socket.replace("Authorization: Bearer TOKEN\r\n", "").encode() + b"\x81\x92\0\0\0\0" + b'{"token": "TOKEN"}')
dictionary("connection", ["TOKEN", "STREAM", "GET ", "HEAD ", "POST ", " HTTP/1.1\r\n", "Range: bytes=", "Content-Length: ", "Transfer-Encoding: chunked\r\n", "Connection: close\r\n", "Expect: 100-continue\r\n",
                          "If-Range: ", "\r\n\r\n", "/stream/", "/api/v1/", "Upgrade: websocket\r\n", "Sec-WebSocket-Extensions: permessage-deflate\r\n"])

# ---- libtorrent ----
seed("lt_torrent_info", single, multi)
seed("lt_parse_magnet_uri", magnet, magnet2)
