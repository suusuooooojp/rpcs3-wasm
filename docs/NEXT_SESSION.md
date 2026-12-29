# Next Session Resume Guide

Current HEAD: `0.24.0-wasm` (branch `main`, base `4cfc3b2`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.24.0-wasm`
- **Full-Stack Real Chrome WASM Homebrew Boot E2E (`tests/e2e/browser_cdp_e2e.mjs`)**: Added section `3c` loading compiled `web/wasm/rpcs3_wasm.{js,wasm}` via `globalThis.createRpcs3Wasm()` inside Chrome `159.0.8154.112`.
  - Encrypted 64-byte `SCE\0` SELF/SPRX rejected with `-2` (no DRM bypass).
  - Real big-endian `EM_PPC64` ELF64 (`PT_LOAD` at `0x10000`) executed `SYS_TTY_WRITE(403)` (`"HELLO PS3-WASM\n"`) + `SYS_PROCESS_EXIT(3)` (`steps=9`, `r3=0`).
  - `RSX` `NV4097_SET_COLOR_CLEAR_VALUE` (`0x1D90`, `0xFF336699`) and `AudioBridge` 440Hz PCM pull (`frames=8192`, `peak=0.250`) verified inside Chrome.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.24.0-wasm`.
- **Verification**: **412 ST / 419 PT C++ assertions, 51 JS assertions, 17 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point — `0.25.0-wasm`)
1. **WASM → WebGPU & AudioWorklet Live Pipeline**: Pipe `RsxCommandProcessor` clear color directly into `WebGpuRenderer.renderDraws()` and stream `WASM AudioBridge` PCM directly into the live `AudioWorklet` -> `AnalyserNode` graph.
2. **PPU VMX/Altivec & SPU Opcode Parity**: Add upstream-verified PPU VMX/VSCR saturation flags and SPU `HBRA`/`HBRR`/`ROTMA`/`ROTMAI` & FP edge cases.
3. **LV2 / PRX / HLE Expansion**: Broaden syscall coverage and NID resolution against `rpcs3/Emu/Cell/`.

## Permanent Policy Constraints
- **Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`)** — no DRM bypass or decryption keys will ever be added.
- **Commercial PS3 games** are not downloaded, bundled, or falsely claimed compatible.
