#!/usr/bin/env bash
# Builds core/ to web/public/tapedream.wasm (standalone WASM, no JS glue) with the pinned emsdk
# in Docker. TrueNAS has no emscripten toolchain, so this always runs in a container.
# Usage: bash web/build-wasm.sh
set -euo pipefail

PROJECT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EMSDK_VERSION="$(tr -d '[:space:]' < "$PROJECT/web/EMSDK_VERSION")"
OUT="web/public/tapedream.wasm"
mkdir -p "$PROJECT/web/public"

# Every td_* function declared in the C API header, plus malloc/free for the host.
EXPORTS="$(grep -oE 'td_[a-z_]+\(' "$PROJECT/core/include/tapedream/c_api.h" | tr -d '(' | sort -u \
    | sed 's/^/"_/; s/$/"/' | paste -sd, -)"
EXPORTS="[$EXPORTS,\"_malloc\",\"_free\"]"

# Sources are listed relative to the project root (the container mounts it at /src).
mapfile -t SOURCES < <(cd "$PROJECT" && find core -name '*.cpp' | LC_ALL=C sort)

docker run --rm --user "$(id -u):$(id -g)" -v "$PROJECT:/src" -w /src "emscripten/emsdk:$EMSDK_VERSION" \
    em++ "${SOURCES[@]}" \
    -Icore -Icore/include \
    -std=c++20 -O3 -msimd128 -ffp-contract=off -fno-exceptions -fno-rtti \
    -sSTANDALONE_WASM --no-entry \
    -sINITIAL_MEMORY=67108864 -sALLOW_MEMORY_GROWTH=0 \
    "-sEXPORTED_FUNCTIONS=$EXPORTS" \
    -o "$OUT"

echo "built $PROJECT/$OUT (emsdk $EMSDK_VERSION, $(wc -c < "$PROJECT/$OUT") bytes)"
