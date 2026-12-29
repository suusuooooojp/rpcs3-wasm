# Next Session Resume Guide

Current HEAD: `0.31.0-wasm` (branch `main`, base `3db0b5e`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.31.0-wasm`
- **PPU VMX (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VCMPGTUB` (`0x206`), `VCMPGTUH` (`0x246`), `VCMPGTUW` (`0x286`), `VCMPGTSB` (`0x306`), `VCMPGTSH` (`0x346`), and `VCMPGTSW` (`0x386`).
- **Full Automated Upstream Audits (`RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`)**:
  - SPU `op11`: `102` handlers checked → **`0` mismatches**.
  - PPU VMX: `74` handlers checked → **`0` mismatches**.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase31_vmx_vcmpgt()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.31.0-wasm`.
- **Verification**: **565 ST / 572 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Immediate Continuation — `0.32.0-wasm`)
1. **Second Multi-Syscall Homebrew ELF64 E2E**: Boot a second synthetic PPC64 ELF64 exercising `SYS_PROCESS_GETPID`, `SYS_TIME`, VMX math, `SYS_TTY_WRITE`, and `SYS_PROCESS_EXIT` inside Chrome 159.
2. **PPU VMX Pack/Unpack (`VPK*`/`VUPK*`) & Float Estimate (`VREFP`/`VRSQRTEFP`/`VLOGEFP`/`VEXPTEFP`)**: Verify exact encodings against `PPUOpcodes.h`.
3. **RSX / WebGPU & LV2/PRX Expansion**: Expand NV4097 command coverage, render-target/depth/blend paths, and HLE NID resolution.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
