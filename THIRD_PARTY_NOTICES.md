# Third-Party Notices

This repository incorporates and builds upon upstream open-source software.

## RPCS3
- **Source**: https://github.com/RPCS3/rpcs3
- **Pinned Commit**: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`
- **License**: GNU General Public License v2.0 (see `LICENSE`)
- **Included Paths**: `rpcs3/` (core source tree and UI icons copied to `web/assets/icons/`)

All upstream RPCS3 copyright notices and license headers inside `rpcs3/` remain intact and unmodified.

## Emscripten
- **Source**: https://github.com/emscripten-core/emscripten
- **License**: MIT / University of Illinois/NCSA Open Source License
- Used as the WebAssembly compiler toolchain (not vendored in this repository).

## WebGPU Specification
- Reference API target for `wasm/graphics/rsx_webgpu/` and `web/js/webgpu_renderer.js`.
- No proprietary SDKs or copyrighted firmware/game data are included in this repository.
