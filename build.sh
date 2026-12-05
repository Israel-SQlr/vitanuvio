#!/bin/sh
# Builds dist/VitaNuvio.vpk. VitaSDK's packer can't handle spaces in paths, so the
# build runs in a space-free temporary copy of the repository.
set -e
: "${VITASDK:?Set VITASDK to your VitaSDK install}"
SRC="$(cd "$(dirname "$0")" && pwd)"
[ -f "$SRC/deps/astro/CMakeLists.txt" ] || { echo "Run: git submodule update --init"; exit 1; }
WORK=/tmp/vitanuvio-build
mkdir -p "$WORK"
rsync -a --delete --exclude .git --exclude build --exclude dist --exclude 'build-*' --exclude screenshots "$SRC/" "$WORK/vitanuvio/"
mkdir -p "$WORK/vitanuvio/build"
cd "$WORK/vitanuvio/build"
cmake .. -DCMAKE_BUILD_TYPE=Release >/dev/null
make -j8
mkdir -p "$SRC/dist"
cp VitaNuvio.vpk "$SRC/dist/VitaNuvio.vpk"
echo "Built: $SRC/dist/VitaNuvio.vpk"
