# Next Session Resume Guide

Current HEAD: `0.27.0-wasm` (branch `main`, base `6a4edae`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.27.0-wasm`
- **PPU VMX (`wasm/cpu/ppu_interpreter.cpp`)**: Added 16 upstream-verified ops: `VMAXUB`/`VMAXUH`/`VMAXUW`/`VMAXSB`/`VMAXSH`/`VMAXSW`/`VMINUB`/`VMINUH`/`VMINUW`/`VMINSB`/`VMINSH`/`VMINSW` + saturating `VSUBUBS`/`VSUBUHS`/`VSUBSBS`/`VSUBSHS` (`VSCR[SAT]`).
- **SPU `op8` RI10 (`wasm/cpu/spu_interpreter.cpp`)**: Added 11 upstream-verified ops: `ORI`/`ORHI`/`ORBI`/`SFHI`/`ANDI`/`ANDHI`/`ANDBI`/`AHI`/`XORI`/`XORHI`/`XORBI`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase27_vmx_minmax_sub_and_spu_imm_logic()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.27.0-wasm`.
- **Verification**: **496 ST / 503 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Immediate Continuation — `0.28.0-wasm`)
1. **PPU VMX Wrapping Arithmetic & Merge/Pack Ops**: Verify & implement `VADDUBM`/`VADDUHM`/`VSUBUBM`/`VSUBUHM`/`VSUBUWM`/`VMRGHB`/`VMRGHH`/`VMRGHW`/`VMRGLB`/`VMRGLH`/`VMRGLW`.
2. **SPU Byte/Halfword Arithmetic & Count Ops**: Verify & implement `CNTB`/`GB`/`SHLH`/`SHLHI`/`SUMB`/etc. missing ops against `SPUOpcodes.h`.
3. **LV2 / PRX / HLE Expansion**: Broaden syscall coverage and NID resolution against `rpcs3/Emu/Cell/`.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
