# Next Session Resume Guide

Current HEAD: `0.26.0-wasm` (branch `main`, base `00bb3b0`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.26.0-wasm`
- **PPU VMX/Altivec `VSCR[SAT]` (`wasm/cpu/ppu_interpreter.cpp`)**: Corrected `0x80` (`VADDUWM`) and added `VADDUBS`/`VADDUHS`/`VADDUWS`/`VADDSBS`/`VADDSHS`/`VADDSWS`/`VSUBUWS`/`VSUBSWS`/`MFVSCR`/`MTVSCR` with exact `VSCR[SAT]` bit 0 handling.
- **SPU `op8` RI10 Compare & Halt (`wasm/cpu/spu_interpreter.cpp`)**: Added `CGTHI`/`CGTBI`/`HGTI`/`CLGTHI`/`CLGTBI`/`HLGTI`/`CEQHI`/`CEQBI`/`HEQI`.
- **Direct Chrome 159 E2E**: Verified WASM `RSX` `NV4097_SET_COLOR_CLEAR_VALUE` → WebGPU pixel readback `[51,102,153,255]` and WASM `AudioBridge` → live `AudioWorkletNode` → `AnalyserNode` (`peak=0.250`).
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.26.0-wasm`.
- **Verification**: **465 ST / 472 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Immediate Continuation — `0.27.0-wasm`)
1. **PPU VMX Saturating Subtracts & Min/Max (`VSUBUBS`/`VSUBUHS`/`VSUBSBS`/`VSUBSHS`/`VMAXSB`/`VMAXSH`/`VMAXSW`/`VMINSB`/`VMINSH`/`VMINSW`/`VMAXUB`/`VMAXUH`/`VMAXUW`/`VMINUB`/`VMINUH`/`VMINUW`)** verified against upstream `PPUOpcodes.h`.
2. **SPU Byte/Halfword Arithmetic & Logic (`AH`/`SFH`/`A`/`SF`/`ANDI`/`ANDHI`/`ANDI`/`ORI`/`ORHI`/`XORI`/`XORHI`)** verified against upstream `SPUOpcodes.h`.
3. **LV2 / PRX / HLE Expansion**: Broaden syscall coverage and NID resolution against `rpcs3/Emu/Cell/`.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
