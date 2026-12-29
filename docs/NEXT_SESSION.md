# Next Session Resume Guide

Current HEAD: `0.23.0-wasm` (branch `main`, base `00736b5`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.23.0-wasm`
- **PPU Cache & MSR Ops (`wasm/cpu/ppu_interpreter.cpp`)**: Added `DCBZ` (128B aligned zero w/ bounds check), `DCBST`, `DCBF`, `DCBTST`, `DCBT`, `ICBI`, `MFMSR`, `MTMSR`, `MTMSRD`.
- **SPU Sync/Hint/Rotate/Halt (`wasm/cpu/spu_interpreter.cpp`)**: Added `SYNC`, `DSYNC`, `HBR`, `ROTQMBI`, `HGT`, `HLGT`, `HEQ`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase23_cache_msr_and_spu_sync_halt()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.23.0-wasm`.
- **Verification**: **412 ST / 419 PT C++ assertions, 51 JS assertions, 12 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point)
1. **Legal Open-Source Homebrew ELF64 Boot E2E**: Test unencrypted PPC64 ELF64 homebrew samples built with `ps3dev/PSL1GHT` (never copyrighted commercial games or encrypted `SELF`/`SPRX`).
2. **Remaining Altivec/VMX & SPU Floating-Point Edge Cases**: Expand `docs/OPCODE_PARITY.md` coverage further toward upstream `PPUInterpreter.cpp` / `SPUInterpreter.cpp`.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
