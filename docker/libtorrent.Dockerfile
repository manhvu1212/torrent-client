# libtorrent 2.1.x, static, Release. Base image for the spike CLI.
FROM debian:trixie-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
      g++ cmake ninja-build git ca-certificates pkg-config \
      libboost-dev libboost-json-dev libboost-system-dev libssl-dev \
 && rm -rf /var/lib/apt/lists/*

ARG LT_TAG=v2.1.3
ARG LT_COMMIT=87b77c039e98200e0e7625ddc5bdc55b44c7f2c1
RUN git -c advice.detachedHead=false clone --depth 1 --branch ${LT_TAG} \
      --recurse-submodules --shallow-submodules https://github.com/arvidn/libtorrent /src/libtorrent \
 && cd /src/libtorrent && git log -1 --format='%H %cd' \
 && git ls-remote --tags origin ${LT_TAG} | grep -q ${LT_COMMIT}

# Fixes a uTP connection that never resumes after the receive window was closed; see the patch.
COPY patches/utp-window-update.patch /src/
RUN git -C /src/libtorrent apply --verbose /src/utp-window-update.patch

RUN cmake -S /src/libtorrent -B /build/libtorrent -G Ninja \
      -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_CXX_STANDARD=20 \
      -DCMAKE_INSTALL_PREFIX=/opt/libtorrent \
 && cmake --build /build/libtorrent -j 10 \
 && cmake --install /build/libtorrent
