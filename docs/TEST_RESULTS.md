# Test Results — `1.15.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1045 passed, 0 failed** | PPU `24.16 MIPS`, SPU `19.01 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1052 passed, 0 failed** | PPU `27.24 MIPS`, SPU `16.50 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.15.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **251 `case` branches** | Incl. `MFSPR PVR`, `MFTB`, `VRSAVE`, `SYNC`/`EIEIO`, 128B granule `LWARX`/`STWCX.` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | All tables `magn=0,1,2,3,4,7` complete |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | Incl. `SYS_TIMER_START`/connect/disconnect, `SYS_EVENT_PORT_DISCONNECT`, `SYS_LWMUTEX_*`, `SYS_EVENT_FLAG_*`, `SYS_RWLOCK_*`, `SYS_PRX_*` |
| Core HLE Registry | **138 NIDs registered** | 30 modules incl. stateful `cellGcmSys` tile/zcull/label tables |
| RSX / WebGPU | **68 `NV4097_*` constants** | `PipelineKey` hashing + Morton `DeswizzleRgba8`, `ConvertArgbToRgba8`, CPU `DecodeDxt1ToRgba8` |
