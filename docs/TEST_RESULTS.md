# Test Results — `2.00.0-wasm`

Updated: 2026-12-30

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1201 passed, 0 failed** | PPU `32.26 MIPS`, SPU `30.79 MIPS`, **0 compiler warnings** |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1208 passed, 0 failed** | PPU `36.77 MIPS`, SPU `26.32 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `2.00.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250`, AudioWorklet 440Hz `peak=0.500` |
| Audio / Input | **Verified** | `AudioBridge::PullFrames()` `master_volume_` scaling & clamping; `InputBridge` multi-pad isolation, edges, rumble, `DisconnectAll()` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **253 `case` branches** | `RunBasicBlock()`, hot basic-block profiler (`bb_hits_[1024]`, threshold 64), `MTFSB0`/`MTFSB1`, sticky `FPSCR` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | `RunBasicBlock()`, hot basic-block profiler (`bb_hits_[1024]`, threshold 64), decrementer `SPU_EVENT_TM`, signal OR/overwrite modes |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | `timer`, `event_port`, `lwmutex`, `event_flag`, `rwlock`, `prx`, 0 warnings |
| Core HLE Registry | **150 unique NIDs registered** | 30 modules incl. stateful `cellGcmSys` + `cellPngDec`/`cellJpgDec`/`cellFont`/`cellGame`/`cellSysutil` expansion |
| RSX / WebGPU | **68 `NV4097_*` constants** | `RsxPipelineCache` in-place update fix (no spurious LRU eviction), `PipelineKey`, LRU eviction conformance, Morton deswizzle, `DecodeToRgba8`, mipmaps, PNG/JPEG/BMP/TGA/DDS, 8×8 glyph & string blitter |
