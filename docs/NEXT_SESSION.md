# Next Session Resume Guide

Current HEAD: `0.18.0-wasm` (branch `main`, base `406fbd3`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.18.0-wasm`
- **Real Google Chrome `159.0.8154.112` CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`)**: Verified `crossOriginIsolated === true`, `SharedArrayBuffer`, `OPFS`, WebGPU Vulkan SwiftShader live gradient triangle + pixel readback `[88, 169, 176, 255]`, live AudioWorklet 440Hz PCM (`peak=0.500`, `rms=0.355`), zero runtime exceptions, and saved real PNG screenshots in `docs/screenshots/`.
- **PPU `OE=1` Overflow (`wasm/cpu/ppu_interpreter.cpp`)**: Added `XER[OV|SO]` handling to `SUBFC`/`SUBFCO`, `ADDC`/`ADDCO`, `SUBF`/`SUBFO`, `NEG`/`NEGO`, `MULLD`/`MULLDO`, `MULLW`/`MULLWO`, `ADD`/`ADDO`.
- **Fixed**: Updated stale `0.1.0-wasm` strings in `web/index.html` to `0.18.0-wasm`.
- **Verification**: **351 ST / 358 PT C++ assertions, 51 JS assertions, 11 Chrome CDP E2E assertions passing, 0 warnings.**

## Concrete Next Tasks (Resume Point)
1. **PPU `TW`/`TD`/`TWI`/`TDI` Trap Conditions & `LSWI`/`STSWI` String Load/Store**: Expand remaining PPU parity against `rpcs3/Emu/Cell/PPUInterpreter.cpp`.
2. **In-App RSX→WebGPU E2E Draw Test**: Wire a built-in headless/browser RSX command submission test through `app.js` → `WebGpuRenderer.renderDraws()` and capture screenshot of actual RPCS3-emulated RSX draw output.
3. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Software Vulkan SwiftShader is used in-sandbox (no physical GPU or hardware speakers).
- Commercial PS3 game booting has not been tested or claimed complete.
- Encrypted `SELF`/`SPRX` remain explicitly rejected (`-2`) with no DRM bypass.
