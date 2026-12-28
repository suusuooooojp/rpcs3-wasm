# Test & Benchmark Results

Date: 2026-12-28  
Upstream RPCS3 Commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Toolchain: Emscripten `7.0.5` (`-O3 -msimd128`), Node.js `v22.24.0`, Google Chrome headless

## Automated Test Suites

| Suite | Mode | Result | Evidence |
| --- | --- | --- | --- |
| C++ WASM Unit Tests | Single-Thread + SIMD128 | **102 passed, 0 failed** | `node build-wasm/rpcs3_wasm_tests.js` |
| C++ WASM Unit Tests | Pthreads (10 cores) + SIMD128 | **102 passed, 0 failed** | `node build-wasm-pthreads/rpcs3_wasm_tests.js` |
| JS Runtime & WASM Load Tests | Node.js ESM | **29 passed, 0 failed** | `node tests/js/browser_runtime.test.mjs` |
| Headless Chrome Serve & COOP/COEP | Chrome + `scripts/serve.sh` | **HTTP 200 OK (all HTML/CSS/JS/PNG/SVG)** | `Cross-Origin-Opener-Policy: same-origin`, `Cross-Origin-Embedder-Policy: require-corp` |

## CPU Interpreter Benchmarks (WASM `-O3 -msimd128`, 1,000,000 instructions)

| Interpreter | Mode | Elapsed (ms) | Throughput (MIPS) | Decode Cache Hits |
| --- | --- | --- | --- | --- |
| PPU Interpreter | Single-Thread + SIMD128 | 40.25 ms | **24.84 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Single-Thread + SIMD128 | 30.21 ms | **33.10 MIPS** | N/A |
| PPU Interpreter | Pthreads + SIMD128 (10 cores) | 38.84 ms | **25.75 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Pthreads + SIMD128 (10 cores) | 31.33 ms | **31.92 MIPS** | N/A |

*Benchmark program: tight 2-instruction loop (`addi`/`b` for PPU, `a`/`br` for SPU). Real game/homebrew throughput will be lower due to memory traffic and syscalls.*

## Bug Found & Fixed During Testing
- **Use-after-free on `MemoryBudget` eviction callbacks**: Destructors for `PpuInterpreter`, `RsxBufferManager`, `RsxTextureManager`, and `RsxPipelineCache` did not unregister their callbacks from the global `MemoryBudget` singleton, causing a `RuntimeError: memory access out of bounds` when a subsequent test triggered 90% eviction. Fixed by adding `UnregisterEvictionCallback()` and invoking it in all four destructors, plus `ClearEvictionCallbacks()` for test teardown.
