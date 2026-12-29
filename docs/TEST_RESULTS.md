# Test Results — `1.45.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1113 passed, 0 failed** | PPU `31.66 MIPS`, SPU `31.24 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1120 passed, 0 failed** | PPU `36.32 MIPS`, SPU `27.84 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.45.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **253 `case` branches** | `RunBasicBlock()`, hot basic-block profiler (`bb_hits_[1024]`, threshold 64), `MTFSB0`/`MTFSB1`, sticky `FPSCR` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | Hot basic-block profiler (`bb_hits_[1024]`, threshold 64), decrementer `SPU_EVENT_TM`, signal OR/overwrite modes |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | `timer`, `event_port`, `lwmutex`, `event_flag`, `rwlock`, `prx` |
| Core HLE Registry | **138 NIDs registered** | 30 modules incl. stateful `cellGcmSys` tile/zcull/label tables |
| RSX / WebGPU | **68 `NV4097_*` constants** | `PipelineKey`, Morton deswizzle, `DecodeToRgba8`, `GenerateMipLevelRgba8`, PNG/JPEG header parsers, 8×8 ASCII glyph rasterizer |
