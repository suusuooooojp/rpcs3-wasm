# Next Session Resume Guide

Current HEAD: `0.29.0-wasm` (branch `main`, base `2a3d600`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.29.0-wasm`
- **Automated Upstream Audits**:
  - SPU `op11`: 99 handlers audited against `SPUOpcodes.h` → **0 mismatches**.
  - PPU VMX: 50 handlers audited against `PPUOpcodes.h` → fixed `VCMPEQFP` (`0x006→0x0C6`) and `VSRW` (`0x2C4→0x284`).
- **PPU VMX (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VCMPEQUB`/`VCMPEQUH`/`VCMPEQUW`/`VSLB`/`VSLH`/`VSRB`/`VSPLTB`/`VSRH`/`VSPLTH`/`VSPLTISB`/`VSPLTISH`/`VSPLTISW`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase29_vmx_cmp_splat_shift_and_fixes()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.29.0-wasm`.
- **Verification**: **539 ST / 546 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Immediate Continuation — `0.30.0-wasm`)
1. **PPU VMX `VPERM` & `VSLDOI`**: Implement `VPERM` (`vop_ma=43`), `VSLDOI` (`vop_ma=44`), `VSRAB`/`VSRAH`/`VSRAW`, `VRLB`/`VRLH`/`VRLW`, `VCMPEQUB`/`VCMPGT*` ops verified against `PPUOpcodes.h`.
2. **SPU Multiply/Channel/FP Audit & Expansion**: Implement remaining SPU multiply/add ops (`MPYHHU`/`MPYHHA`/`MPYHHAU`/`MPYU`).
3. **Second Homebrew ELF E2E**: Boot a multi-feature synthetic PPC64 ELF64 using `SYS_PROCESS_GETPID`, `SYS_TIME`, VMX math, `SYS_TTY_WRITE`, and `SYS_PROCESS_EXIT` inside Chrome 159.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
