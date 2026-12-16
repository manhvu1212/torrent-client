# Spike CLI + bench helper (tracker and cgroup sampler).
FROM tc-libtorrent:2.1.3 AS build
COPY spike /src/spike
RUN cmake -S /src/spike -B /build/spike -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/opt/libtorrent \
 && cmake --build /build/spike

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends libssl3t64 libboost-json1.83.0 python3 \
 && rm -rf /var/lib/apt/lists/*
COPY --from=build /build/spike/tc /usr/local/bin/tc
COPY bench/helper.py /opt/helper.py
