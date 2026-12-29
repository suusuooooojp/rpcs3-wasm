# Test & Benchmark Results

Date: 2026-12-29  
Version: `0.25.0-wasm`  
Upstream RPCS3 Commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Toolchain: Emscripten `7.0.5` (`-O3 -msimd128`), Node.js `v22.24.0`, Google Chrome `159.0.8154.112` (Vulkan SwiftShader)

## Automated Test Suites

| Suite | Mode | Result | Evidence |
| --- | --- | --- | --- |
| C++ WASM Unit Tests | Single-Thread + SIMD128 | **433 passed, 0 failed** (incl. P25 SPU `ROTMA`/`ROTMAI`/`ROTH`/`ROTHI`/`ROTHM`/`ROTHMI`/`ROTMAH`/`ROTMAHI`/`SHLH`/`SHLHI`/`STOPD`) | `node build-wasm/rpcs3_wasm_tests.js` |
| C++ WASM Unit Tests | Pthreads (10 cores) + SIMD128 | **440 passed, 0 failed** (incl. P25..P13 integration + concurrent PPU/SPU workers) | `node build-wasm-pthreads/rpcs3_wasm_tests.js` |
| JS Runtime & WASM Load Tests | Node.js ESM | **51 passed, 0 failed** (incl. PRX/HLE exports & encrypted SPRX rejection, 440Hz PCM round-trip) | `node tests/js/browser_runtime.test.mjs` |
| **Real Browser CDP E2E** | **Chrome 159 (SwiftShader Vulkan + WebGpuRenderer + WASM Homebrew ELF64 + AudioWorklet)** | **17 passed, 0 failed, 0 warnings** (`selfRc=-2`, `elfRc=0`, `steps=9`, `r3=0`, `tty="HELLO PS3-WASM\n"`, `rsxClearOk=true`, `AudioBridge` 440Hz `frames=8192`, `peak=0.250`, `WebGpuRenderer.renderDraws()` ok, `AudioWorklet` `peak=0.500`, `rms=0.355`) | `node tests/e2e/browser_cdp_e2e.mjs` + `docs/screenshots/e2e_webgpu_canvas.png` |

## CPU Interpreter Benchmarks (WASM `-O3 -msimd128`, 1,000,000 instructions)

| Interpreter | Mode | Elapsed (ms) | Throughput (MIPS) | Decode Cache Hits |
| --- | --- | --- | --- | --- |
| PPU Interpreter | Single-Thread + SIMD128 | 42.56 ms | **23.50 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Single-Thread + SIMD128 | 32.63 ms | **30.65 MIPS** | N/A |
| PPU Interpreter | Pthreads + SIMD128 (10 cores) | 36.12 ms | **27.68 MIPS** | 999,998 / 1,000,000 |
| SPU Interpreter | Pthreads + SIMD128 (10 cores) | 40.88 ms | **24.46 MIPS** | N/A |

*Benchmark program: tight 2-instruction loop (`addi`/`b` for PPU, `a`/`br` for SPU).*

## Historical Bug Fixes
- **Phase 2 (`407fac3`)**: Fixed use-after-free in `MemoryBudget` eviction callbacks.
- **0.19.0-wasm (`5f98380`)**: Fixed unconditional `TW`/`TWI` trap bug to evaluate 5-bit `TO` conditions.
- **0.21.0-wasm (`0cb878c`)**: Fixed `PrxLoader::LoadModule` skipping `SHF_ALLOC` sections when `e_phnum == 0` and overwriting `mod.mapped_size`.
