#!/usr/bin/env bash
set -euo pipefail

BUILD_PTHREADS="${1:-OFF}"
BUILD_DIR="build-wasm"
if [[ "$BUILD_PTHREADS" == "ON" ]]; then
    BUILD_DIR="build-wasm-pthreads"
fi

if ! command -v emcmake >/dev/null 2>&1; then
    if [[ -f "/opt/emsdk/emsdk_env.sh" ]]; then
        # shellcheck disable=SC1091
        source /opt/emsdk/emsdk_env.sh >/dev/null 2>&1
    else
        echo "ERROR: emcmake not found. Install and source Emscripten SDK first." >&2
        exit 1
    fi
fi

mkdir -p "$BUILD_DIR" web/wasm
emcmake cmake -S . -B "$BUILD_DIR" -G Ninja \
    -DRPCS3_WASM_SIMD=ON \
    -DRPCS3_WASM_PTHREADS="$BUILD_PTHREADS" \
    -DRPCS3_WASM_BUILD_TESTS=ON

cmake --build "$BUILD_DIR"
ls -lh web/wasm/
