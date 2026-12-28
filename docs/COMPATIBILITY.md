# Compatibility & Status Matrix

Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

Status vocabulary: `Implemented`, `Partially Implemented`, `Not Implemented`, `Tested`, `Browser Verified`, `Native Parity Verified`.

| Subsystem | Status | Notes / Limitations |
| --- | --- | --- |
| Emscripten Build (Single-Thread + SIMD128) | Implemented / Tested | Clean build (`rpcs3_wasm.wasm` ~252+ KB). |
| Emscripten Build (Pthreads + SIMD128) | Implemented / Tested | Verified on 10 cores in Node.js (real 2-thread `std::thread` PPU execution test passes); COOP/COEP headers verified. |
| 2.3 GB Memory Budget Manager | Implemented / Tested | Hard cap `2,300,000,000` B, 80% warning, 90% LRU eviction, **95% throttle**, 100% safe stop. Callback lifecycle bug fixed. |
| PPU Interpreter (PowerPC 64-bit) | Partially Implemented / Tested | Core ALU, CR logical ops, 64-bit rotates, LL/SC atomics, FPU (incl. `FRES`/`FRE`/`FRSQRTE`/`FCTIW`/`FCTID`/`MFFS`/`MTFSF`), VMX SIMD128, decode cache (**25.59–27.24 MIPS**). 1,266 LOC vs upstream 7,915 LOC — full upstream parity pending. |
| SPU Interpreter (Cell SPU) | Partially Implemented / Tested | 256 KB LS, RRR ops, compares, shifts/rotates, bitwise, multiply, float est., `ABSDB`/`AVGB`/`GBH`/`GBB`/`CGTB`/`CNTB`/`CLGTB`/`FESD`/`FRDS`/`CEQB`, `RCHCNT`, `MFC_GET`/`MFC_PUT` DMA (**31.57–33.64 MIPS**). 530 LOC vs upstream 3,363 LOC — full upstream parity pending. |
| ELF64 / PRX PowerPC64 Loader & HLE | Partially Implemented / Tested | `PT_LOAD` mapping, OPD entry/TOC resolution, explicit encrypted `SELF`/`SPRX` rejection (`-2`). Unencrypted PRX/ELF64 relocatable loader (`ET_SCE_PPURELOCATABLEEXEC`/`ET_DYN`/`ET_REL`, `SHT_RELA` relocations, `UnloadModule()`) and NID-based `HleModuleRegistry` exported to WASM & `EmulatorHost` (`loadPrx`/`unloadPrx`/`getPrxLoadedCount`/`getHleUnresolvedCount`). |
| LV2 Kernel Syscalls | Partially Implemented / Tested | Process (`getpid`, `exit`, `get_sdk_version`), real guest PPU threads (`41`, `43–48`, `52–53` with dedicated 64 KiB stacks on shared guest memory), fine-grained locks + `std::condition_variable` blocking waits/wakeups + `CELL_ETIMEDOUT` + `CELL_EDEADLK`, semaphores, cond vars (`105–109`), real SPU thread groups (`165` exit_status, `166` set_argument, `170` create, `171` destroy, `172` initialize, `173` start, `178` join, `181` write_ls, `182` read_ls — independent `SpuInterpreter` + 256 KiB LS + MFC DMA + concurrent Pthreads workers), memory, timers/timebase (`79.8 MHz`), TTY, VFS (`801–804`, `808`, `809`, `814`, `818`). |
| RSX Command Processor (NV4097) | Partially Implemented / Tested | Viewport, scissor, clear, surface/depth/stencil/blend/shader state registers, `DRAW_ARRAYS`, `DRAW_INDEX_ARRAY`, semaphores, reports, deduplicated `UnhandledMethods()` diagnostic log, WASM submit/stats & draw-list/clear-color exports. |
| RSX → WGSL Shader Translator | Partially Implemented / Tested | Translates core VP/FP ops, swizzles, writemasks, saturate, `TEX`/`TXP`, `DPH`/`DST`/`SSG`/`LIT`, `IF`/`ELSE`/`ENDIF` structural control flow, caching; explicitly errors on unsupported opcodes. |
| RSX Pipeline/Texture/Buffer/RT/Sync/Query | Partially Implemented / Tested | Lazy texture upload, BC fallback flag, 256 B uniform alignment, MSAA clamp warnings; `WebGpuRenderer` adds pipeline cache (`depthTest`/`depthWrite`/`blendEnable`), `createSampler()`, `createTextureBindGroup()`, `depthStencilAttachment` in `renderDraws()`, vertex/index buffers, RGBA8 textures, estimated GPU byte tracking, `device.lost` recovery handler, and `destroy()`; wired to `consumeRsxDraws()`/`getRsxClearColor()`. Live browser screenshot E2E pending. |
| Web Audio API & AudioWorklet | Implemented / Tested | C++ ring buffer + SRC + `PushTestTone()` non-silent 440Hz PCM verified JS↔WASM; `AudioWorkletProcessor` overrun/stats reporting added. Real browser speaker output E2E pending. |
| Gamepad API / Keyboard Bridge | Implemented / Tested | DualShock 3 mapping, rumble detection, keyboard fallback. |
| OPFS / IndexedDB VFS | Implemented / Tested | Saves/lists/reads user-supplied files with automatic fallback; hydrates persisted files into `/dev_hdd0/<name>` via `rpcs3_wasm_mount_vfs_file` on boot. |
| RPCS3 Desktop UI Reproduction | Implemented / Browser Verified | Authentic upstream `rpcs3/Icons/`, Qt Fusion dark layout, COOP/COEP HTTP 200 verified. |
| Playwright Browser E2E Tests | Not Implemented | Playwright is not yet installed in the sandbox environment. |
| Native RPCS3 Parity Verification | Not Implemented | Planned once full upstream opcode test vectors are extracted. |
| Full Commercial PS3 Game Booting | Not Implemented | Do not claim 0.7.0 Full Port completion until all items above are complete and verified. |
