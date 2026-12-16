# torrent-client (working title)

A BitTorrent client built on [libtorrent](https://github.com/arvidn/libtorrent) 2.1.x. So far: the core service (`core/`), and
from P0 a CLI and a bench that compares it with qBittorrent. There is no user interface yet.

| Path | What it is |
|---|---|
| `core/` | `torrent-core`: the engine as a service with an HTTP + WebSocket API (`core/openapi.json`); options in `core/src/main.cpp` |
| `core/tests/` | Integration tests on a local swarm; need `torrent-core`, `tc` and Python 3 |
| `docker/core.Dockerfile` | Headless image, and the tests on Linux (`--target test`) |
| `spike/` | `tc`: creates, seeds and downloads v1 / v2 / hybrid torrents and magnets, prints timings as JSON |
| `docker/` | `libtorrent.Dockerfile` (static libtorrent 2.1.3), `spike.Dockerfile` (`tc` + bench helper) |
| `bench/bench.py` | Runs a closed local swarm in Docker and measures `tc` and qBittorrent 5.3.1 |
| `bench/core_many.py` | Time and memory of the core with 10 000 torrents |
| `bench/smoke_native.py` | Checks a native `tc` build on 127.0.0.1, without Docker |
| `bench/sandbox_run.py` | Compares an installed uTorrent with `tc.exe` inside Windows Sandbox (needs 10.99.0.1 and 10.99.0.2 on its network card) |
| `bench/utp_probe.py`, `bench/utp_stall.py` | Diagnose uTP: transport used and packet loss; A/B test of two builds for stalled connections |
| `bench/disk_native.py` | Disk write path of a native Windows build, for example with and without the OS cache |
| `spike/shell/`, `bench/shells.py` | The same page in a plain WebView2 window (C++) and in Tauri, and a script that compares them |
| `patches/` | Our patch on libtorrent 2.1.3: a uTP connection could stall forever after the receiver was blocked on disk |
| `spike/vcpkg-ports/` | vcpkg overlay port that applies the same patch on Windows (keep both copies equal) |
| `bench/helper.py` | Tracker and cgroup CPU / memory sampler used inside the bench network |

## Run

Needs Docker and Python 3 on the host, nothing else.

```
docker build -f docker/libtorrent.Dockerfile -t tc-libtorrent:2.1.3 .
docker build -f docker/spike.Dockerfile -t tc-spike .
python bench/bench.py setup
python bench/bench.py download --transport tcp
python bench/bench.py clean
```

`python bench/bench.py --help` lists the other scenarios.

### Native Windows build

Needs Visual Studio Build Tools 2022 (C++ workload), CMake and a bootstrapped vcpkg clone in `VCPKG_ROOT`.

```
cmake -S spike -B build/win -G "Visual Studio 17 2022" -A x64 -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DVCPKG_OVERLAY_PORTS=%CD%/spike/vcpkg-ports
cmake --build build/win --config Release
python bench/smoke_native.py build/win/Release/tc.exe
```

## Reading the numbers

- CPU time and memory come from the container's cgroup. `anon_peak_mb` leaves out the page cache and mapped files.
- The swarm is a Docker bridge on one machine: useful for comparing clients with each other, not for predicting
  speed on the internet.
- Compare only rows with the same `transport`: the TCP-only and TCP + uTP results differ several times over here.
- qBittorrent runs with its defaults except: DHT, PeX and LSD off (closed swarm), WebUI login off (port bound to
  127.0.0.1), and a 100 ms refresh interval so that completion can be timed.
