# Next Session Resume Guide

Current HEAD: `0.10.0-wasm` (branch `main`, base `deaaca7`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.10.0-wasm`
- **PRX / ELF64 Relocatable Loader & HLE Registry (`wasm/loader/prx_loader.{h,cpp}`)**:
  - Unencrypted big-endian PPC64 `ET_SCE_PPURELOCATABLEEXEC` (`0xFFA4`), `ET_DYN`, and `ET_REL` loader with `PT_LOAD` mapping, section/symtab/strtab parsing, `SHT_RELA` relocations (`R_PPC64_RELATIVE`, `R_PPC64_ADDR64`, `R_PPC64_ADDR32`, `R_PPC64_REL32`, `R_PPC64_ADDR16_LO/HI/HA`), `UnloadModule()`, and explicit encrypted `SPRX`/`SELF` rejection.
  - NID-based `HleModuleRegistry` with unresolved-import logging (no fake NID stubs).
- **LV2 SPU Thread Group Syscalls (`wasm/lv2/lv2_bridge.{h,cpp}`)**:
  - Added `Lv2SpuThreadGroup`, `spu_mu_`, and exact upstream syscalls `170` (create), `171` (destroy), `173` (start), and `178` (join).
- **WebGPU Device Loss Handling (`web/js/webgpu_renderer.js`)**:
  - Added `device.lost` promise handler to mark unavailable, log warning, and call `destroy()`.
- **Verification**: 233 ST / 240 PT C++ tests passing, 47 JS tests passing, 0 C++ compiler warnings.

## Concrete Next Tasks (Resume Point)
1. **Wire `PrxLoader` / `HleModuleRegistry` into WASM Exports & Browser**: Export PRX loading/unloading and unresolved-import inspection to `web/js/emulator_host.js`.
2. **Connect `SpuInterpreter` to `Lv2SpuThreadGroup`**: Add `sys_spu_thread_initialize` (`172`), runner callback, and real concurrent `SpuInterpreter` execution under Pthreads.
3. **Upstream PPU/SPU Parity**: Extract opcode test vectors from `rpcs3/Emu/Cell/{PPU,SPU}Interpreter.cpp` and expand remaining instructions with boundary/special-value tests.
4. **Playwright E2E Suite**: Install Playwright + Chromium in CI/dev environment and add real browser WebGPU Canvas screenshot, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence E2E tests.
5. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results in a compatibility matrix.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
