# Compatibility & Status Matrix

Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

This table tracks verified, working functionality honestly. Nothing is marked "Implemented" unless it compiles and passes automated tests.

| Subsystem | Status | Notes / Limitations |
| --- | --- | --- |
| Emscripten Build (Single-Thread + SIMD128) | Implemented & Tested | Clean build (`rpcs3_wasm.wasm` ~252 KB, `rpcs3_wasm.js` ~75 KB). |
| Emscripten Build (Pthreads + SIMD128) | Implemented & Tested | Verified with Node.js (10 cores). Requires COOP/COEP in browser. |
| 2.3 GB Memory Budget Manager | Implemented & Tested | Hard cap `2,300,000,000` B, 80% warning, 90% eviction, safe stop. |
| PPU Interpreter (Core ALU/Branch/Load/Store/FPU/VMX) | Partial (Foundation Verified) | Core PowerPC subset + decode cache + VMX SIMD128 tested. Full upstream `PPUInterpreter.cpp` integration remains. |
| SPU Interpreter (Local Store / Core SIMD / MFC DMA) | Partial (Foundation Verified) | 256 KB LS, core SIMD ops, `MFC_GET`/`MFC_PUT` DMA tested. Full upstream `SPUInterpreter.cpp` integration remains. |
| LV2 Syscalls | Partial (Minimal) | `sys_process_exit` (3), `sys_time_get_current_time` (145), `sys_tty_write` (403); others return explicit `CELL_ENOSYS`. |
| RSX Command Processor (NV4097) | Partial (Core Implemented) | Viewport, scissor, clear, `DRAW_ARRAYS`, `DRAW_INDEX_ARRAY`, semaphores, reports. |
| RSX → WGSL Shader Translator | Partial (IR + Raw Subset) | Translates core VP/FP ops, swizzles, writemasks, saturate, `TEX`/`TXP`, caching; explicitly errors on unsupported opcodes. |
| RSX Pipeline/Texture/Buffer/RT/Sync/Query Managers | Implemented & Tested | Lazy texture upload, BC fallback flag, 256 B uniform alignment, MSAA clamp warnings. |
| Web Audio API Bridge | Implemented (Host + Ring Buffer) | 48 kHz SRC ring buffer tested; live `AudioWorklet` streaming hookup pending. |
| Gamepad API / Keyboard Bridge | Implemented & Tested | DualShock 3 mapping, rumble capability detection, keyboard fallback. |
| OPFS / IndexedDB VFS | Implemented & Tested | Saves/lists user-supplied files with automatic fallback. |
| RPCS3 Desktop UI Reproduction | Implemented (Core Shell) | Uses authentic upstream `rpcs3/Icons/`, Qt Fusion dark layout, menus, toolbar, list/grid, docks, Memory Monitor, dialogs. |
| Full Commercial PS3 Game Booting | Not Yet Achieved | Requires full upstream `PPUInterpreter`/`SPUInterpreter`, complete LV2/PRX loader, and complete NV4097/Cg shader coverage. |
