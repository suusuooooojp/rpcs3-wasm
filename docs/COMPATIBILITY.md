# Compatibility & Status Matrix

Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

Status vocabulary: `Implemented`, `Partially Implemented`, `Not Implemented`, `Tested`, `Browser Verified`, `Native Parity Verified`.

| Subsystem | Status | Notes / Limitations |
| --- | --- | --- |
| Emscripten Build (Single-Thread + SIMD128) | Implemented / Tested | Clean build (`rpcs3_wasm.wasm` ~252+ KB). |
| Emscripten Build (Pthreads + SIMD128) | Implemented / Tested | Verified on 10 cores in Node.js; COOP/COEP headers verified. |
| 2.3 GB Memory Budget Manager | Implemented / Tested | Hard cap `2,300,000,000` B, 80% warning, 90% LRU eviction, **95% throttle**, 100% safe stop. Callback lifecycle bug fixed. |
| PPU Interpreter (PowerPC 64-bit) | Partially Implemented / Tested | Core ALU, CR logical ops, 64-bit rotates, LL/SC atomics, FPU, VMX SIMD128, decode cache (24.8–25.8 MIPS). Not yet Native Parity Verified against full `PPUInterpreter.cpp`. |
| SPU Interpreter (Cell SPU) | Partially Implemented / Tested | 256 KB LS, RRR ops (`FMA`/`FMS`/`FNMS`/`SELB`/`SHUFB`), compares, shifts/rotates, bitwise, multiply, float est., `RCHCNT`, `MFC_GET`/`MFC_PUT` DMA (31.9–33.1 MIPS). Full upstream parity pending. |
| ELF64 PowerPC64 Loader | Partially Implemented / Tested | `PT_LOAD` mapping, OPD entry/TOC resolution, explicit encrypted `SELF` rejection. Browser upload hookup pending. |
| LV2 Kernel Syscalls | Partially Implemented / Tested | Process (`getpid`, `exit`, `get_sdk_version`), mutex, semaphore, memory (`allocate`/`free`/`get_user_memory_size`), timers/timebase (`79.8 MHz`), TTY. `sys_fs_*` and `sys_ppu_thread_create` pending. |
| RSX Command Processor (NV4097) | Partially Implemented / Tested | Viewport, scissor, clear, `DRAW_ARRAYS`, `DRAW_INDEX_ARRAY`, semaphores, reports. |
| RSX → WGSL Shader Translator | Partially Implemented / Tested | Translates core VP/FP ops, swizzles, writemasks, saturate, `TEX`/`TXP`, caching; explicitly errors on unsupported opcodes. Control flow pending. |
| RSX Pipeline/Texture/Buffer/RT/Sync/Query | Implemented / Tested | Lazy texture upload, BC fallback flag, 256 B uniform alignment, MSAA clamp warnings. |
| Web Audio API & AudioWorklet | Partially Implemented / Tested | C++ ring buffer + SRC tested; `audio_worklet_processor.js` added; live AudioWorklet streaming hookup pending. |
| Gamepad API / Keyboard Bridge | Implemented / Tested | DualShock 3 mapping, rumble detection, keyboard fallback. |
| OPFS / IndexedDB VFS | Implemented / Tested | Saves/lists user-supplied files with automatic fallback. |
| RPCS3 Desktop UI Reproduction | Implemented / Browser Verified | Authentic upstream `rpcs3/Icons/`, Qt Fusion dark layout, COOP/COEP HTTP 200 verified in headless Chrome. |
| Native RPCS3 Parity Verification | Not Implemented | Planned for next phase once full upstream opcode vectors are extracted. |
| Full Commercial PS3 Game Booting | Not Implemented | Do not claim Full Port completion until all items above are complete and verified. |
