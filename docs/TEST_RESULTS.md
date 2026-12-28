# Test & Benchmark Results

Date: 2026-12-28  
Version: `0.17.0-wasm`  
Upstream RPCS3 Commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Toolchain: Emscripten `7.0.5` (`-O3 -msimd128`), Node.js `v22.24.0`, Google Chrome headless

## Automated Test Suites

| Suite | Mode | Result | Evidence |
| --- | --- | --- | --- |
| C++ WASM Unit Tests | Single-Thread + SIMD128 | **343 passed, 0 failed** (incl. P17 PPU `DIVWO`/`DIVDO`/`DIVWUO` `XER[OV|SO]` & SPU `ROTQBYBI`/`ROTQMBYBI`/`SHLQBYBI`/`ROTQBI`/`SHLQBI`/`ROTQBII`) | `node build-wasm/rpcs3_wasm_tests.js` |
| C++ WASM Unit Tests | Pthreads (10 cores) + SIMD128 | **350 passed, 0 failed** (incl. P17 + P16 + P15 + P14 + P13 integration + concurrent PPU/SPU workers) | `node build-wasm-pthreads/rpcs3_wasm_tests.js` |
| JS Runtime & WASM Load Tests | Node.js ESM | **51 passed, 0 failed** (incl. PRX/HLE exports & encrypted SPRX rejection, 440Hz PCM round-trip) | `node tests/js/browser_runtime.test.mjs` |
| Headless Chrome Serve & COOP/COEP | Chrome + `scripts/serve.sh` | **HTTP 200 OK (all 12 assets)** | `Cross-Origin-Opener-Policy: same-origin`, `Cross-Origin-Embedder-Policy: require-corp` |

## CPU Interpreter Benchmarks (WASM `-O3 -msimd128`, 1,000,000 instructions)

| Interpreter | Mode | Elapsed (ms) | Throughput (MIPS) | Decode Cache Hits |
| --- | --- | --- | --- | --- |
| PPU Interpreter | Single-Thread + SIMD128 | 40.60 ms | **24.63 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Single-Thread + SIMD128 | 41.83 ms | **23.91 MIPS** | N/A |
| PPU Interpreter | Pthreads + SIMD128 (10 cores) | 36.85 ms | **27.14 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Pthreads + SIMD128 (10 cores) | 41.30 ms | **24.21 MIPS** | N/A |

*Benchmark program: tight 2-instruction loop (`addi`/`b` for PPU, `a`/`br` for SPU).*

## Historical Bug Fixes
- **Phase 2 (`407fac3`)**: Fixed use-after-free in `MemoryBudget` eviction callbacks by adding `UnregisterEvictionCallback()` and invoking it in all four cache/pool destructors.
