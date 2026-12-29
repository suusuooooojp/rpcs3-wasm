# Next Session Resume Guide

Current HEAD: `0.28.0-wasm` (branch `main`, base `f5ad39e`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.28.0-wasm`
- **Upstream-Verified SPU Opcode Fixes (`wasm/cpu/spu_interpreter.cpp`)**:
  - Fixed `ORC` (`0x249` → `0x2C9`) and `EQV` (`0x248` → `0x249`).
  - Added `CGTH` (`0x248`), `CLGTH` (`0x2C8`), `CEQH` (`0x3C8`), and `GB` (`0x1B0`).
- **PPU VMX (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VADDUBM`/`VADDUHM`/`VSUBUBM`/`VSUBUHM`/`VSUBUWM`/`VMRGHB`/`VMRGHH`/`VMRGHW`/`VMRGLB`/`VMRGLH`/`VMRGLW`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase28_vmx_wrap_merge_and_spu_half_cmp()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.28.0-wasm`.
- **Verification**: **515 ST / 522 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Immediate Continuation — `0.29.0-wasm`)
1. **PPU VMX Compare/Splat/Shift Ops**: Verify & implement `VCMPEQUB`/`VCMPEQUH`/`VCMPEQUW`/`VSPLTB`/`VSPLTH`/`VSPLTISB`/`VSPLTISH`/`VSPLTISW`/`VSLB`/`VSLH`/`VSRB`/`VSRH` against `PPUOpcodes.h`.
2. **SPU Multiply/Channel/FP Edge Cases**: Audit remaining `op11` encodings against `SPUOpcodes.h`.
3. **LV2 / PRX / HLE & RSX/WebGPU Expansion**: Expand real homebrew compatibility, shader/texture/render-target support, and Chrome CDP E2E checks.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
