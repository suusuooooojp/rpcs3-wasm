# Test Results — `1.70.0-wasm`

Updated: 2026-12-30

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1152 passed, 0 failed** | PPU `33.94 MIPS`, SPU `28.70 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1159 passed, 0 failed** | PPU `36.21 MIPS`, SPU `25.10 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.70.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **253 `case` branches** | `RunBasicBlock()`, hot basic-block profiler (`bb_hits_[1024]`, threshold 64), `MTFSB0`/`MTFSB1`, sticky `FPSCR` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | `RunBasicBlock()`, hot basic-block profiler (`bb_hits_[1024]`, threshold 64), decrementer `SPU_EVENT_TM`, signal OR/overwrite modes |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | `timer`, `event_port`, `lwmutex`, `event_flag`, `rwlock`, `prx` |
| Core HLE Registry | **150 unique NIDs registered** | 30 modules incl. stateful `cellGcmSys` + `cellPngDec`/`cellJpgDec`/`cellFont`/`cellGame`/`cellSysutil` expansion |
| RSX / WebGPU | **68 `NV4097_*` constants** | `PipelineKey`, Morton deswizzle, `DecodeToRgba8`, mipmaps, `DetectImageContainer`, `DecodeContainerToRgba8` (BMP/TGA/DDS), PNG/JPEG headers, 8×8 glyph & string blitter |
