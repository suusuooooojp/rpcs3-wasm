# Next Session Resume Guide

Current HEAD: `0.14.0-wasm` (branch `main`, base `7ab746d`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.14.0-wasm`
- **PRX `module_start` / `module_stop` Real Guest PPU Execution (`wasm/loader/prx_loader.{h,cpp}`)**:
  - `ExecuteModuleEntry()` validates alignment & module bounds, saves/restores PPU state, runs real PowerPC64 instructions up to `kReturnSentinel` (`0xFFFFFFF0`).
  - `StartModule()` rolls back to `Loaded` on trap or non-zero return; `StopModule()` executes `fini_entry` before transitioning to `Finalized`.
- **Real SPU Atomic Reservation DMA (`wasm/cpu/spu_interpreter.{h,cpp}`)**:
  - `MFC_GETLLAR_CMD` (`0xD0`), `MFC_PUTLLC_CMD` (`0xB4`), `MFC_PUTLLUC_CMD` (`0xB0`), `MFC_RdAtomicStat` (`27`), thread-safe 128B reservation table (`g_spu_res_mu`), real invalidation & conflict detection.
- **5 Upstream-Verified SPU Opcodes (`wasm/cpu/spu_interpreter.cpp`)**:
  - `SFH` (`0x048`), `AH` (`0x0C8`), `FSM` (`0x1B4`), `SUMB` (`0x253`), `MPYHH` (`0x3C6`).
- **Verification**: **308 ST / 315 PT C++ assertions passing, 51 JS assertions passing, 0 C++ warnings.**

## Concrete Next Tasks (Resume Point)
1. **Upstream PPU/SPU Parity Expansion**: Add remaining `FSMB`/`FSMH`, bit-level quadword shifts (`ROTQMBY`/`SHLQBII`), and PPU/SPU FPU NaN/Inf/denormal/rounding-mode boundary tests.
2. **Playwright Chromium E2E**: Install Playwright + Chromium in CI/dev environment and capture real WebGPU Canvas screenshots, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence evidence.
3. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
