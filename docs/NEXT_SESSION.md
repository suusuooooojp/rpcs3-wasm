# Next Session Resume Guide

Current HEAD: `0.16.0-wasm` (branch `main`, base `caa7a32`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.16.0-wasm`
- **PPU Multi-Word Load/Store (`wasm/cpu/ppu_interpreter.cpp`)**: `LMW` (`op=46`), `STMW` (`op=47`).
- **Upstream-Verified SPU Carry/Borrow Ops (`wasm/cpu/spu_interpreter.cpp`)**: `BG` (`0x042`), `CG` (`0x0C2`), `ADDX` (`0x340`), `SFX` (`0x341`).
- **Tests (`tests/cpp/test_suite.cpp`)**: `test_phase16_lmw_stmw_and_spu_carry()`.
- **Verification**: **323 ST / 330 PT C++ assertions passing, 51 JS assertions passing, 0 C++ warnings.**

## Concrete Next Tasks (Resume Point)
1. **SPU Quadword Shift/Rotate by Bits (`ROTQBYBI`/`SHLQBYBI`)**: Verify exact `op11` encodings in `rpcs3/Emu/Cell/SPUOpcodes.h` and implement + test.
2. **PPU `DIVWO`/`DIVDO` & `TW`/`TD` Trap Conditions**: Expand integer/trap parity against `rpcs3/Emu/Cell/PPUInterpreter.cpp`.
3. **Playwright Chromium E2E**: Install Playwright + Chromium in CI/dev environment and capture real WebGPU Canvas screenshots, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence evidence.
4. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
