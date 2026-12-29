# Next Session Resume Guide

Current HEAD: `0.21.0-wasm` (branch `main`, base `7afa5ef`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.21.0-wasm`
- **PRX `R_PPC64_REL24` Patching & Live Cross-Module Execution (`wasm/loader/prx_loader.{h,cpp}`)**: Added `PrxPendingReloc` and patched `R_PPC64_REL24` (`10`), `ADDR64`, `ADDR32`, `REL32` in `ResolveImportsAcrossModules(handle, mem, mem_size)`.
- **PPU `MTFSF` `FPSCR[RN]` (`wasm/cpu/ppu_interpreter.cpp`)**: Wired `std::fesetround()` from `state_.fpscr & 3u` (WASM hardware only exposes `FE_TONEAREST`).
- **SPU (`wasm/cpu/spu_interpreter.cpp`)**: Added `ORX` (`0x1F0`), `XSWD` (`0x2A6`), `XSHW` (`0x2AE`), `XSBH` (`0x2B6`).
- **Tests (`tests/cpp/test_suite.cpp`)**: `test_phase21_prx_rel24_stub_patching_and_fpscr_rn()` proving live `app.prx:module_start(100)` → patched `b` → `libmath.prx:add_42(100)` → `142`.
- **Verification**: **373 ST / 380 PT C++ assertions, 51 JS assertions, 12 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point)
1. **SPU Unit Tests for `ORX`/`XSWD`/`XSHW`/`XSBH` + Additional SPU Opcodes**: Verify all 4 newly added SPU ops with signed boundary values and expand further against `rpcs3/Emu/Cell/SPUOpcodes.h`.
2. **PRX `PT_LOAD` / `R_PPC64_ADDR16_*` Cross-Module Relocation Support**: Extend `PrxPendingReloc` patching to cover `LO`/`HI`/`HA` halfword relocations.
3. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Software Vulkan SwiftShader is used in-sandbox (no physical GPU or hardware speakers).
- Commercial PS3 game booting has not been tested or claimed complete.
- Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`) with no DRM bypass.
