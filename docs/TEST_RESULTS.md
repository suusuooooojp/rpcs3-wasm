# Test Results — `1.20.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **1056 passed, 0 failed** | PPU `24.32 MIPS`, SPU `18.81 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **1063 passed, 0 failed** | PPU `23.97 MIPS`, SPU `17.92 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `1.20.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| PPU Opcode Cases (`ppu_interpreter.cpp`) | **251 `case` branches** | Atomic 128B cache-line reservation epoch (`LWARX`/`LDARX`/`STWCX.`/`STDCX.`), `MFSPR PVR`, `MFTB`, `VRSAVE`, `SYNC`/`EIEIO` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | All tables `magn=0,1,2,3,4,7` complete |
| LV2 Syscalls (`lv2_bridge.cpp`) | **130 `case SYS_*` handlers** | `timer`, `event_port`, `lwmutex`, `event_flag`, `rwlock`, `prx` |
| Core HLE Registry | **138 NIDs registered** | 30 modules incl. stateful `cellGcmSys` tile/zcull/label tables |
| RSX / WebGPU | **68 `NV4097_*` constants** | `PipelineKey` hashing, Morton `DeswizzleRgba8`, `ConvertArgbToRgba8`, CPU `DecodeDxt1`/`Dxt23`/`Dxt45` |
