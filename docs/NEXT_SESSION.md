# Next Session Resume Guide

Current HEAD: `0.15.0-wasm` (branch `main`, base `4552ad4`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.15.0-wasm`
- **Upstream-Verified PPU Opcodes (`wasm/cpu/ppu_interpreter.cpp`)**: `MULHDU` (`xo=9`), `POPCNTB` (`xo=122`), `CMPB` (`xo=508`).
- **Upstream-Verified SPU Opcodes (`wasm/cpu/spu_interpreter.cpp`)**: `FSMH` (`0x1B5`), `FSMB` (`0x1B6`), `ROTQMBY` (`0x1DD`), `ROTQMBII` (`0x1F9`), `SHLQBII` (`0x1FB`).
- **FPU Boundary Tests (`tests/cpp/test_suite.cpp`)**: `test_phase15_opcode_parity_and_fpu_boundaries()` verifying PPU & SPU NaN, `+Inf`, `-Inf`, and `-0.0` behavior.
- **Verification**: **320 ST / 327 PT C++ assertions passing, 51 JS assertions passing, 0 C++ warnings.**

## Concrete Next Tasks (Resume Point)
1. **SPU Carry/Borrow Word Ops**: Add `CG`, `ADDX`, `BG`, `SFX` verified in `rpcs3/Emu/Cell/SPUOpcodes.h`.
2. **PPU `LMW`/`STMW` & `DIVWO`/`DIVDO`**: Expand integer/memory coverage against `rpcs3/Emu/Cell/PPUInterpreter.cpp`.
3. **Playwright Chromium E2E**: Install Playwright + Chromium in CI/dev environment and capture real WebGPU Canvas screenshots, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence evidence.
4. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
