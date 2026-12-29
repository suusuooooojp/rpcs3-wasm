# Test Results — `1.10.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1029 passed, 0 failed** | PPU `26.27 MIPS`, SPU `25.64 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1036 passed, 0 failed** | PPU `27.32 MIPS`, SPU `18.28 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.10.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **251 `case` branches** | Incl. `MFTB`, `VRSAVE`, `SYNC`/`EIEIO`, `LFIWAX`/`STFIWX`, `FRIN`/`FRIZ`/`FRIP`/`FRIM`, `FCPSGN` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | All tables `magn=0,1,2,3,4,7` complete |
| LV2 Syscalls (`lv2_bridge.cpp`) | **126 `case SYS_*` handlers** | Incl. `SYS_TIMER_*`, `SYS_LWMUTEX_*`, `SYS_EVENT_FLAG_*`, `SYS_RWLOCK_*`, `SYS_PRX_*`, `SYS_TIME_GET_SYSTEM_TIME` |
| Core HLE Registry | **138 NIDs registered** | 30 modules incl. stateful `cellGcmSys`, `cellAudio`, `cellPad`, `cellNetCtl`, `cellSysutil`, `cellSpurs`, `cellMsgDialog`, `sceNpTrophy` |
| RSX / WebGPU | **68 `NV4097_*` constants** | Full `PipelineKey` hashing + Morton Z-order `DeswizzleRgba8` & `ConvertArgbToRgba8` |
