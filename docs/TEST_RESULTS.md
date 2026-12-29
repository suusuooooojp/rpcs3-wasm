# Test Results — `1.30.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1089 passed, 0 failed** | PPU `25.81 MIPS`, SPU `19.49 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1096 passed, 0 failed** | PPU `25.98 MIPS`, SPU `17.49 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.30.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **253 `case` branches** | `MTFSB0`/`MTFSB1`, RN sync on `MTFSFI`/`MTFSF`/`MTFSB*`, sticky `FPSCR` `FX`/`VX`/`ZX`/`FPRF`, atomic 128B reservation epoch |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | All tables complete; decrementer `SPU_EVENT_TM`, signal OR/overwrite modes, `MFC_TAG_UPDATE_EVENT` |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | `timer`, `event_port`, `lwmutex`, `event_flag`, `rwlock`, `prx` |
| Core HLE Registry | **138 NIDs registered** | 30 modules incl. stateful `cellGcmSys` tile/zcull/label tables |
| RSX / WebGPU | **68 `NV4097_*` constants** | `PipelineKey`, Morton deswizzle, `DecodeToRgba8` (`DXT1/23/45`/`ARGB`/`R5G6B5`/`B8`/`G8B8`), `GenerateMipLevelRgba8` |
