# Torrent Client (working title)

A BitTorrent client for Windows, built on [libtorrent](https://github.com/arvidn/libtorrent) 2.1.x. A personal project:
there are no published releases, and the installer is not signed.

- BitTorrent v1, v2 and hybrid torrents, magnet links, DHT, PEX, µTP, encryption, WebTorrent
- Watch films while they download (HTTP range requests, the pieces at the playing position first), in the app or in VLC / mpv
- RSS with download rules, speed schedule, labels, seeding limits, watched folders, torrent creation, IP block lists
- Bind all traffic to one network adapter (a VPN) and stop when it is gone
- A local API (OpenAPI + WebSocket), the qBittorrent API for Sonarr and Radarr, a webhook
- Remote control from other devices in the home network, and an Android app for it
- In Vietnamese and English

The core (`core/`) runs as a service with an API; the user interface (`ui/`) is a web page that the core serves; the
desktop application (`desktop/`) shows it in a window and looks after the core. The CLI and the bench from the first
phase compare it with qBittorrent and uTorrent.

MIT licence (`LICENSE`). libtorrent is under the BSD licence; `patches/` holds one change to it.

The core writes `core.log` (one JSON object per line, times in UTC) in its data directory, on Windows
`%LOCALAPPDATA%\io.github.manhvu1212.torrentclient`; every ten minutes a line `health` with its memory, handles,
threads and peers. The desktop shell writes `shell.log` there about updates.

| Path | What it is |
|---|---|
| `core/` | `torrent-core`: the engine as a service with an HTTP + WebSocket API (`core/openapi.json`); options in `core/src/main.cpp` |
| `ui/` | User interface: React, TypeScript, Vite. `npm run dev` with a running core, or `bench/demo.py` for made-up torrents |
| `desktop/` | Desktop application for Windows: Tauri shell, tray icon, installer; `test/e2e.mjs` drives the real application |
| `android/` | Remote control for Android: shows the page of the core and adds what a browser on a phone cannot do |
| `core/tests/` | Integration tests on a local swarm; need `torrent-core`, `tc` and Python 3 |
| `core/fuzz/`, `docker/fuzz.Dockerfile` | Fuzz targets with sanitizers; how to run them is in the Dockerfile. `bench/fuzz_sandbox.py` runs the Windows builds in Windows Sandbox |
| `docker/core.Dockerfile` | Headless image, and the tests on Linux (`--target test`) |
| `spike/` | `tc`: creates, seeds and downloads v1 / v2 / hybrid torrents and magnets, prints timings as JSON |
| `docker/` | `libtorrent.Dockerfile` (static libtorrent 2.1.3), `spike.Dockerfile` (`tc` + bench helper) |
| `bench/bench.py` | Runs a closed local swarm in Docker and measures `tc` and qBittorrent 5.3.1 |
| `bench/core_many.py` | Time and memory of the core with 10 000 torrents |
| `bench/watch.py` | Watching while downloading: a film to try it, and how long a jump takes (`--measure`); needs ffmpeg |
| `bench/killswitch.py` | Takes the chosen network adapter away during a download and counts what leaves through the other one |
| `bench/ws_tracker.py`, `bench/webpeer.html` | WebTorrent tracker for tests, and a peer that runs in a browser |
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

### Desktop application and installer

Needs the native build of the core (as above, with `core` and `build/core` instead of `spike` and `build/win`), Node.js and Rust.

```
npm install --prefix ui
cd desktop
npm install
set CARGO_TARGET_DIR=..\build\desktop
npm run build
node test/e2e.mjs ../build/desktop/release ../build/win/Release/tc.exe
```

The installer is in `build/desktop/release/bundle/nsis`.

Such a build never looks for updates. `desktop/release.mjs` makes one that does: it signs the installer with a key of
Tauri's updater and writes `latest.json`; `--publish` puts both on the releases page of this repository. The comment at
its top says what it needs.

### Android app

Needs the Android SDK (platform 36) and the JDK of Android Studio.

```
cd android
gradlew assembleDebug lintDebug
```

## Reading the numbers

- CPU time and memory come from the container's cgroup. `anon_peak_mb` leaves out the page cache and mapped files.
- The swarm is a Docker bridge on one machine: useful for comparing clients with each other, not for predicting
  speed on the internet.
- Compare only rows with the same `transport`: the TCP-only and TCP + uTP results differ several times over here.
- qBittorrent runs with its defaults except: DHT, PeX and LSD off (closed swarm), WebUI login off (port bound to
  127.0.0.1), and a 100 ms refresh interval so that completion can be timed.
