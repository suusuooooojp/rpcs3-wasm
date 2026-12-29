# Next Session Resume Guide

Current HEAD: `0.22.0-wasm` (branch `main`, base `0cb878c`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.22.0-wasm`
- **SPU Control-Word Mask Generators (`wasm/cpu/spu_interpreter.cpp`)**: Added `CBX`/`CHX`/`CWX`/`CDX` (`0x1D4–0x1D7`) and `CBD`/`CHD`/`CWD`/`CDD` (`0x1F4–0x1F7`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase22_spu_control_word_masks()` covering `ORX`, `XSWD`, `XSHW`, `XSBH`, `CBD`, `CHD`, `CWD`, `CDD`, `CBX`.
- **Verification**: **391 ST / 398 PT C++ assertions, 51 JS assertions, 12 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point)
1. **Real `app.js` PPC64 ELF64 Homebrew Boot E2E**: Load a real unencrypted PPC64 ELF64 homebrew binary via `EmulatorHost.loadElf()` inside Chrome 159 CDP E2E and verify TTY output + `SYS_PROCESS_EXIT` + encrypted `SCE\0` rejection (`-2`).
2. **SPU Remaining Arithmetic/Branch/Hint Opcodes** (`SPUInterpreter.cpp` parity expansion).
3. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Software Vulkan SwiftShader is used in-sandbox (no physical GPU or hardware speakers).
- Commercial PS3 game booting has not been tested or claimed complete.
- Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`) with no DRM bypass.
