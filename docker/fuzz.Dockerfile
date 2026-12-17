# Fuzzing with libFuzzer, AddressSanitizer and UndefinedBehaviorSanitizer. Build tc-libtorrent:2.1.3 first (libtorrent.Dockerfile).
#
#   docker build -f docker/fuzz.Dockerfile -t tc-fuzz .
#   docker run --rm --network none -v tc-fuzz-corpus:/corpus tc-fuzz 60            all targets, 60 s each
#   docker run --rm --network none -v tc-fuzz-corpus:/corpus tc-fuzz 600 api       one target
#   docker run --rm --network none -v tc-fuzz-corpus:/corpus --entrypoint /fuzz/api tc-fuzz /corpus/api-findings/crash-...
#
# Always without a network: the inputs are allowed to name any address.
FROM tc-libtorrent:2.1.3 AS build
RUN apt-get update && apt-get install -y --no-install-recommends clang lld libclang-rt-dev llvm libsqlite3-dev libcurl4-openssl-dev libpugixml-dev python3 \
 && rm -rf /var/lib/apt/lists/*
ENV CC=clang CXX=clang++ \
    CXXFLAGS="-O1 -g -fno-omit-frame-pointer -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all -DTORRENT_USE_ASSERTS=1" \
    CFLAGS="-O1 -g -fno-omit-frame-pointer -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" LDFLAGS="-fuse-ld=lld -fsanitize=address,undefined"
RUN cmake -S /src/libtorrent -B /build/lt-fuzz -G Ninja -DCMAKE_BUILD_TYPE=None -DBUILD_SHARED_LIBS=OFF -DCMAKE_CXX_STANDARD=20 -DCMAKE_INSTALL_PREFIX=/opt/lt-fuzz \
 && cmake --build /build/lt-fuzz && cmake --install /build/lt-fuzz
COPY core /src/core
RUN cmake -S /src/core/fuzz -B /fuzz -G Ninja -DCMAKE_BUILD_TYPE=None -DCMAKE_PREFIX_PATH=/opt/lt-fuzz -DLIBTORRENT_SOURCE=/src/libtorrent \
 && cmake --build /fuzz
RUN python3 /src/core/fuzz/seeds.py /src/core/openapi.json /seeds
ENV ASAN_OPTIONS=symbolize=1:detect_container_overflow=0 UBSAN_OPTIONS=print_stacktrace=1:symbolize=1 ASAN_SYMBOLIZER_PATH=/usr/bin/llvm-symbolizer LANG=C.UTF-8
ENTRYPOINT ["sh", "/src/core/fuzz/run.sh"]
CMD ["60"]
