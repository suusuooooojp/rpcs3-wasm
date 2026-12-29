# Next Session Resume Guide

Current HEAD: `0.30.0-wasm` (branch `main`, base `2d5205f`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.30.0-wasm`
- **PPU VMX (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VPERM` (`0x2B`), `VSLDOI` (`0x2C`), `VRLB` (`0x004`), `VRLH` (`0x044`), `VRLW` (`0x084`), `VSRAB` (`0x304`), `VSRAH` (`0x344`), and `VSRAW` (`0x384`).
- **SPU (`wasm/cpu/spu_interpreter.cpp`)**: Added `MPYHHU` (`0x3CE`), `MPYHHA` (`0x346`), and `MPYHHAU` (`0x34E`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase30_vmx_perm_rot_sra_and_spu_mpy()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.30.0-wasm`.
- **Verification**: **557 ST / 564 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Immediate Continuation — `0.31.0-wasm`)
1. **PPU VMX `VCMPGT*` & `VPK*`/`VUPK*` Ops**: Implement `VCMPGTUB`/`VCMPGTUH`/`VCMPGTUW`/`VCMPGTSB`/`VCMPGTSH`/`VCMPGTSW` verified against `PPUOpcodes.h`.
2. **Re-run Automated Upstream Audits**: Confirm 0 mismatches across all PPU VMX & SPU `op11` handlers.
3. **Second Homebrew ELF64 E2E**: Boot a second multi-syscall synthetic PPC64 ELF64 (`SYS_PROCESS_GETPID` + `SYS_TTY_WRITE` + VMX + `SYS_PROCESS_EXIT`) inside Chrome 159.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
