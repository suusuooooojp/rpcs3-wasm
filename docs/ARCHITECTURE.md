# Architecture — rpcs3-wasm

`rpcs3-wasm` compiles a browser-native WebAssembly port layer (`wasm/`) alongside the pinned upstream RPCS3 source tree (`rpcs3/`, commit `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`) and hosts it inside a faithful Qt-inspired web UI (`web/`).

## Directory Layout

- `rpcs3/` — Pinned upstream RPCS3 source tree (GPL-2.0, preserved unmodified).
- `wasm/` — Emscripten C++20 WebAssembly core:
  - `platform/` — Big-endian helpers, WASM capability detection (`SIMD128`, `Pthreads`), `MemoryBudget` (2.3 GB ceiling).
  - `cpu/` — `PpuInterpreter` (PowerPC 64-bit, decode cache, VMX SIMD128) & `SpuInterpreter` (128 SIMD regs, 256 KB Local Store, MFC DMA).
  - `graphics/rsx_webgpu/` — Dedicated RSX → WebGPU backend:
    - `rsx_webgpu.cpp` (coordinator)
    - `rsx_command_processor.cpp` (NV4097 FIFO parser)
    - `rsx_shader_translator.cpp` (instruction-level VP/FP → WGSL translator + cache)
    - `rsx_pipeline_cache.cpp` (bounded LRU pipeline cache)
    - `rsx_texture_manager.cpp` (lazy upload + BC/DXT CPU decode fallback flag)
    - `rsx_buffer_manager.cpp` (buffer reuse pool + 256 B uniform alignment)
    - `rsx_framebuffer.cpp` (viewport/scissor clamp/clear state)
    - `rsx_render_target.cpp` (format mapping + MSAA clamping diagnostics)
    - `rsx_sync.cpp` (fences & NV4097 semaphores)
    - `rsx_query.cpp` (occlusion/timestamp report queries)
  - `audio/` — Ring buffer & 48 kHz sample-rate converter for Web Audio API.
  - `input/` — DualShock 3 state bridge for Gamepad API & keyboard fallback.
  - `lv2/` — LV2 syscall dispatcher (`sys_process_exit`, `sys_tty_write`, `sys_time_get_current_time`, explicit `ENOSYS` logging).
  - `wasm_exports.cpp` — C ABI exported to JavaScript.
- `web/` — Decoupled browser runtime & faithful RPCS3 UI using authentic icons from `rpcs3/Icons/`.
- `tests/` — C++ unit tests (`tests/cpp/test_suite.cpp`, executed inside WASM) and JS runtime tests (`tests/js/browser_runtime.test.mjs`).
- `scripts/` — Build (`build_wasm.sh`), test (`run_tests.sh`), and COOP/COEP dev server (`serve.sh`).
- `.github/workflows/ci.yml` — Automated Emscripten builds (single-thread & Pthreads), tests, and artifact uploads.

## Threading & SIMD

- WebAssembly **SIMD128** (`-msimd128`) is enabled by default and accelerates PPU VMX and SPU 128-bit vector ops.
- WebAssembly **Pthreads** (`-pthread -sPTHREAD_POOL_SIZE=4`) is supported when served with COOP/COEP headers (`scripts/serve.sh`), with a verified single-thread fallback build.
