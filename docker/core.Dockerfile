# torrent-core as a headless service. Build tc-libtorrent:2.1.3 first (libtorrent.Dockerfile).
FROM tc-libtorrent:2.1.3 AS build
RUN apt-get update && apt-get install -y --no-install-recommends libsqlite3-dev libcurl4-openssl-dev libpugixml-dev && rm -rf /var/lib/apt/lists/*
COPY core /src/core
RUN cmake -S /src/core -B /build/core -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/opt/libtorrent \
 && cmake --build /build/core

# docker build -f docker/core.Dockerfile --target test -t tc-core-test . && docker run --rm tc-core-test   (needs tc-spike)
FROM tc-spike AS test
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates openssl libsqlite3-0 libcurl4t64 libpugixml1v5 && rm -rf /var/lib/apt/lists/*
COPY --from=build /build/core/torrent-core /usr/local/bin/torrent-core
COPY core/tests /src/core/tests
COPY bench/helper.py bench/ws_tracker.py /src/bench/
ENV PYTHONDONTWRITEBYTECODE=1 LANG=C.UTF-8
CMD ["python3", "/src/core/tests/test_core.py", "/usr/local/bin/torrent-core", "/usr/local/bin/tc"]

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates libssl3t64 libboost-json1.83.0 libsqlite3-0 libcurl4t64 libpugixml1v5 \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --uid 1000 --create-home core && mkdir /data /downloads && chown core /data /downloads
COPY --from=build /build/core/torrent-core /usr/local/bin/torrent-core
USER core
VOLUME ["/data", "/downloads"]
EXPOSE 7117 6881/tcp 6881/udp
ENTRYPOINT ["torrent-core", "--data-dir", "/data", "--download-dir", "/downloads", "--listen", "0.0.0.0:7117"]
