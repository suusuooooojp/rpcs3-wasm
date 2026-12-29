# Next Session Resume Guide

Current HEAD: `0.19.0-wasm` (branch `main`, base `e94952d`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.19.0-wasm`
- **PPU Conditional Traps (`wasm/cpu/ppu_interpreter.cpp`)**: Fixed unconditional `TW`/`TWI` bug with exact PowerPC 5-bit `TO` evaluation and added 64-bit `TD`/`TDI`.
- **PPU String Load/Store (`wasm/cpu/ppu_interpreter.cpp`)**: Added `LSWI` (`xo=597`) and `STSWI` (`xo=725`) with bounds-checked `MemoryFault`.
- **`WebGpuRenderer` Real Browser E2E (`tests/e2e/browser_cdp_e2e.mjs`)**: Verified `WebGpuRenderer.init()` (`bcTextures=true`, `tsQuery=true`), `createVertexBuffer()`, and `renderDraws()` live in Chrome `159.0.8154.112`.
- **Verification**: **359 ST / 366 PT C++ assertions, 51 JS assertions, 12 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point)
1. **SPU Hint/Interrupt/Remaining Arithmetic Opcodes & FPU Rounding Modes**: Continue closing opcode parity gaps against upstream `SPUInterpreter.cpp` / `PPUInterpreter.cpp`.
2. **PRX Multi-Module Dependency / Import Resolution**: Resolve cross-PRX imports via `HleModuleRegistry` + loaded PRX export maps.
3. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Software Vulkan SwiftShader is used in-sandbox (no physical GPU or hardware speakers).
- Commercial PS3 game booting has not been tested or claimed complete.
- Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`) with no DRM bypass.
