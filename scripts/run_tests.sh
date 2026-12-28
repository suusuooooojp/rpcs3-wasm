#!/usr/bin/env bash
set -euo pipefail

echo "=== Running WASM C++ Unit Tests (Single-Thread + SIMD128) ==="
node build-wasm/rpcs3_wasm_tests.js

if [[ -f "build-wasm-pthreads/rpcs3_wasm_tests.js" ]]; then
    echo "=== Running WASM C++ Unit Tests (Pthreads + SIMD128) ==="
    node build-wasm-pthreads/rpcs3_wasm_tests.js
fi

echo "=== Running JavaScript Runtime & WASM Load Tests ==="
node tests/js/browser_runtime.test.mjs
