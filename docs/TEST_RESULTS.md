# Test & Benchmark Results

Date: 2026-12-28  
Version: `0.11.0-wasm`  
Upstream RPCS3 Commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Toolchain: Emscripten `7.0.5` (`-O3 -msimd128`), Node.js `v22.24.0`, Google Chrome headless

## Automated Test Suites

| Suite | Mode | Result | Evidence |
| --- | --- | --- | --- |
| C++ WASM Unit Tests | Single-Thread + SIMD128 | **233 passed, 0 failed** (incl. PRX/HLE, SPU groups & 2 guest PPU threads) | `node build-wasm/rpcs3_wasm_tests.js` |
| C++ WASM Unit Tests | Pthreads (10 cores) + SIMD128 | **240 passed, 0 failed** (incl. PRX/HLE, SPU groups, 2 concurrent guest PPU threads, event-port wakeup & mutex contention) | `node build-wasm-pthreads/rpcs3_wasm_tests.js` |
| JS Runtime & WASM Load Tests | Node.js ESM | **51 passed, 0 failed** (incl. PRX/HLE exports & encrypted SPRX rejection, 440Hz PCM round-trip) | `node tests/js/browser_runtime.test.mjs` |
| Headless Chrome Serve & COOP/COEP | Chrome + `scripts/serve.sh` | **HTTP 200 OK (all 12 assets)** | `Cross-Origin-Opener-Policy: same-origin`, `Cross-Origin-Embedder-Policy: require-corp` |

## CPU Interpreter Benchmarks (WASM `-O3 -msimd128`, 1,000,000 instructions)

| Interpreter | Mode | Elapsed (ms) | Throughput (MIPS) | Decode Cache Hits |
| --- | --- | --- | --- | --- |
| PPU Interpreter | Single-Thread + SIMD128 | 38.94 ms | **25.68 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Single-Thread + SIMD128 | 31.80 ms | **31.45 MIPS** | N/A |
| PPU Interpreter | Pthreads + SIMD128 (10 cores) | 34.29 ms | **29.17 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Pthreads + SIMD128 (10 cores) | 29.95 ms | **33.39 MIPS** | N/A |

*Benchmark program: tight 2-instruction loop (`addi`/`b` for PPU, `a`/`br` for SPU).*

## Historical Bug Fixes
- **Phase 2 (`407fac3`)**: Fixed use-after-free in `MemoryBudget` eviction callbacks by adding `UnregisterEvictionCallback()` and invoking it in all four cache/pool destructors.
