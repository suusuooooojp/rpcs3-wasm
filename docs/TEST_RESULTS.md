# Test & Benchmark Results

Date: 2026-12-29  
Version: `0.21.0-wasm`  
Upstream RPCS3 Commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Toolchain: Emscripten `7.0.5` (`-O3 -msimd128`), Node.js `v22.24.0`, Google Chrome `159.0.8154.112` (Vulkan SwiftShader)

## Automated Test Suites

| Suite | Mode | Result | Evidence |
| --- | --- | --- | --- |
| C++ WASM Unit Tests | Single-Thread + SIMD128 | **373 passed, 0 failed** (incl. P21 live cross-PRX `R_PPC64_REL24` `b` execution → `142`, `MTFSF` `FPSCR[RN]`) | `node build-wasm/rpcs3_wasm_tests.js` |
| C++ WASM Unit Tests | Pthreads (10 cores) + SIMD128 | **380 passed, 0 failed** (incl. P21..P13 integration + concurrent PPU/SPU workers) | `node build-wasm-pthreads/rpcs3_wasm_tests.js` |
| JS Runtime & WASM Load Tests | Node.js ESM | **51 passed, 0 failed** (incl. PRX/HLE exports & encrypted SPRX rejection, 440Hz PCM round-trip) | `node tests/js/browser_runtime.test.mjs` |
| **Real Browser CDP E2E** | **Chrome 159 (SwiftShader Vulkan + WebGpuRenderer + AudioWorklet)** | **12 passed, 0 failed, 0 warnings** (`WebGpuRenderer.renderDraws()` ok, `bcTextures=true`, `tsQuery=true`, pixel `[88,169,176,255]`, AudioWorklet 440Hz `peak=0.500`, `rms=0.355`) | `node tests/e2e/browser_cdp_e2e.mjs` + `docs/screenshots/e2e_webgpu_canvas.png` |

## CPU Interpreter Benchmarks (WASM `-O3 -msimd128`, 1,000,000 instructions)

| Interpreter | Mode | Elapsed (ms) | Throughput (MIPS) | Decode Cache Hits |
| --- | --- | --- | --- | --- |
| PPU Interpreter | Single-Thread + SIMD128 | 40.61 ms | **24.62 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Single-Thread + SIMD128 | 41.77 ms | **23.94 MIPS** | N/A |
| PPU Interpreter | Pthreads + SIMD128 (10 cores) | 36.59 ms | **27.33 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Pthreads + SIMD128 (10 cores) | 42.18 ms | **23.71 MIPS** | N/A |

*Benchmark program: tight 2-instruction loop (`addi`/`b` for PPU, `a`/`br` for SPU).*

## Historical Bug Fixes
- **Phase 2 (`407fac3`)**: Fixed use-after-free in `MemoryBudget` eviction callbacks by adding `UnregisterEvictionCallback()` and invoking it in all four cache/pool destructors.
