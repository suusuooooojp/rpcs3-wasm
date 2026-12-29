# Next Session Resume Guide

Current HEAD: `0.25.0-wasm` (branch `main`, base `b86f28e`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.25.0-wasm`
- **SPU Halfword/Algebraic Rotate & Shift Ops (`wasm/cpu/spu_interpreter.cpp`)**: Verified exact `op11` encodings against upstream `rpcs3/Emu/Cell/SPUOpcodes.h` and implemented `ROTMA`, `ROTMAI`, `ROTH`, `ROTHI`, `ROTHM`, `ROTHMI`, `ROTMAH`, `ROTMAHI`, `SHLH`, `SHLHI`, and `STOPD`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase25_spu_rot_shift_halfword_and_stopd()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.25.0-wasm`.
- **Verification**: **433 ST / 440 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point — `0.26.0-wasm`)
1. **WASM → WebGPU & AudioWorklet Live Pipeline**: Pipe `RsxCommandProcessor` clear color directly into `WebGpuRenderer.renderDraws()` and stream `WASM AudioBridge` PCM directly into the live `AudioWorklet` -> `AnalyserNode` graph.
2. **PPU VMX/Altivec & SPU Opcode Parity**: Add upstream-verified PPU VMX/VSCR saturation flags and SPU immediate halt/compare forms (`HGTI`, `HLGTI`, `HEQI`, `CEQBI`, `CEQHI`, `CLGTBI`, `CLGTHI`).
3. **LV2 / PRX / HLE Expansion**: Broaden syscall coverage and NID resolution against `rpcs3/Emu/Cell/`.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
