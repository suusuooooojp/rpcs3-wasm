# Test Results — `1.40.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1105 passed, 0 failed** | PPU `32.24 MIPS`, SPU `28.39 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1112 passed, 0 failed** | PPU `35.94 MIPS`, SPU `25.11 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.40.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **253 `case` branches** | Hot basic-block profiler (`bb_hits_[1024]`, threshold 64), `MTFSB0`/`MTFSB1`, sticky `FPSCR` `FX`/`VX`/`ZX`/`FPRF` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | Hot basic-block profiler (`bb_hits_[1024]`, threshold 64), decrementer `SPU_EVENT_TM`, signal OR/overwrite modes |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | `timer`, `event_port`, `lwmutex`, `event_flag`, `rwlock`, `prx` |
| Core HLE Registry | **138 NIDs registered** | 30 modules incl. stateful `cellGcmSys` tile/zcull/label tables |
| RSX / WebGPU | **68 `NV4097_*` constants** | `PipelineKey`, Morton deswizzle, `DecodeToRgba8`, `GenerateMipLevelRgba8`, `ParsePngHeader`/`CRC32`, `ParseJpegHeader` (`SOF0`/`SOF2`) |
