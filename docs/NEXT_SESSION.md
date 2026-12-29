# Next Session Resume Guide

Current HEAD: `0.20.0-wasm` (branch `main`, base `5f98380`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.20.0-wasm`
- **PRX Multi-Module Cross-Import Resolution (`wasm/loader/prx_loader.{h,cpp}`)**: Added `PrxModule::resolved_imports`, `ResolveExportGlobal()`, and `ResolveImportsAcrossModules()` with honest preservation of genuinely missing symbols.
- **Tests (`tests/cpp/test_suite.cpp`)**: `test_phase20_prx_cross_module_imports()`.
- **Verification**: **365 ST / 372 PT C++ assertions, 51 JS assertions, 12 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point)
1. **SPU Remaining Arithmetic/Branch Opcodes & FPU Rounding Modes (`FPSCR[RN]`)**: Continue closing upstream parity gaps against `SPUInterpreter.cpp` / `PPUInterpreter.cpp`.
2. **PRX `R_PPC64_REL24` / Import Stub Patching**: Patch cross-module resolved import addresses directly into guest PLT/branch stubs.
3. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Software Vulkan SwiftShader is used in-sandbox (no physical GPU or hardware speakers).
- Commercial PS3 game booting has not been tested or claimed complete.
- Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`) with no DRM bypass.
