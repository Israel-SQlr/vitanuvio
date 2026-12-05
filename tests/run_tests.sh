#!/bin/sh
# Runs the host-side core tests (JSON, Stremio protocol, storage, stream reader)
# with AddressSanitizer + UBSan. Requires a C compiler (Xcode CLT on macOS).
set -e
cd "$(dirname "$0")/.."
OUT="${TMPDIR:-/tmp}/nuvio-tests"
mkdir -p "$OUT"
cc -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined \
   -DDATA_DIR="\"$OUT/data\"" -o "$OUT/test_core" \
   -Isrc/core tests/test_core.c src/core/json.c src/core/addon.c src/core/common.c src/core/store.c src/core/reader.c src/core/sync.c src/core/audio_boost.c src/core/subs.c -lpthread
ASAN_OPTIONS=detect_leaks=0 "$OUT/test_core"
