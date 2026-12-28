# Next Session Resume Guide

Current HEAD: `0.11.0-wasm` (branch `main`, base `5efc63c`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.11.0-wasm`
- **PRX / HLE Browser WASM Exports (`wasm/wasm_exports.cpp`, `CMakeLists.txt`, `web/js/emulator_host.js`)**:
  - Wired `PrxLoader` and `HleModuleRegistry` into `EmulatorInstance` with reset cleanup in `rpcs3_wasm_reset()`.
  - Exported `rpcs3_wasm_load_prx`, `rpcs3_wasm_unload_prx`, `rpcs3_wasm_prx_get_loaded_count`, and `rpcs3_wasm_hle_get_unresolved_count`.
  - Added `loadPrx()`, `unloadPrx()`, `getPrxLoadedCount()`, and `getHleUnresolvedCount()` in `web/js/emulator_host.js`.
  - Verification: 233 ST / 240 PT C++ tests passing, **51 JS tests passing**, 0 C++ compiler warnings.

## Concrete Next Tasks (Resume Point)
1. **Connect `SpuInterpreter` to `Lv2SpuThreadGroup`**: Add `sys_spu_thread_initialize` (`172`), runner callback, and real concurrent `SpuInterpreter` execution under Pthreads.
2. **Upstream PPU/SPU Parity**: Extract opcode test vectors from `rpcs3/Emu/Cell/{PPU,SPU}Interpreter.cpp` and expand remaining instructions with boundary/special-value tests.
3. **Playwright E2E Suite**: Install Playwright + Chromium in CI/dev environment and add real browser WebGPU Canvas screenshot, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence E2E tests.
4. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results in a compatibility matrix.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
