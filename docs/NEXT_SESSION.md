# Next Session Resume Guide

Current HEAD: `0.17.0-wasm` (branch `main`, base `8515e7f`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.17.0-wasm`
- **PPU `DIV*O` Overflow (`wasm/cpu/ppu_interpreter.cpp`)**: `DIVDUO`/`DIVWUO`/`DIVDO`/`DIVWO` with `XER[OV]` and sticky `XER[SO]`.
- **Upstream-Verified SPU Quadword Shifts/Rotates (`wasm/cpu/spu_interpreter.cpp`)**: `ROTQBYBI` (`0x1CC`), `ROTQMBYBI` (`0x1CD`), `SHLQBYBI` (`0x1CF`), `ROTQBI` (`0x1D8`), `SHLQBI` (`0x1DB`), `ROTQBII` (`0x1F8`).
- **Tests (`tests/cpp/test_suite.cpp`)**: `test_phase17_div_overflow_and_spu_qshift()`.
- **Verification**: **343 ST / 350 PT C++ assertions passing, 51 JS assertions passing, 0 C++ warnings.**

## Concrete Next Tasks (Resume Point)
1. **PPU `ADD*O`/`SUBF*O`/`MULL*O` Overflow & `TW`/`TD` Trap Conditions**: Expand integer/trap parity against `rpcs3/Emu/Cell/PPUInterpreter.cpp`.
2. **RSX WebGPU Draw-List & PRX Dependency Resolution**: Continue expanding real runtime integration across PRX imports, LV2 syscalls, and RSX draw state.
3. **Playwright Chromium E2E**: Install Playwright + Chromium in CI/dev environment and capture real WebGPU Canvas screenshots, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence evidence.
4. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
