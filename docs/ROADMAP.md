# Roadmap — rpcs3-wasm

Base repository: `suusuooooojp/rpcs3-wasm` (Branch: `main`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed Milestones
- [x] **M0 — Repository & CI Foundation** (`6c56892`): Emscripten 7.0.5 CMake/Ninja build, SIMD128, Pthreads & single-thread builds, GitHub Actions CI green on both targets.
- [x] **M1 — Memory Budget Manager** (`407fac3`): Strict `2,300,000,000` byte cap with 80% warning, 90% LRU eviction, 95% allocation throttle, 100% safe stop, destructor callback unregistration (fixed use-after-free).
- [x] **M2 — PPU / SPU Interpreter Expansion** (`407fac3`): CR logical ops, 64-bit rotates, atomic LL/SC, `CNTLZW`/`CNTLZD`, sign extension, byte-reverse & indexed loads/stores, extended FPU/VMX SIMD128; SPU `SELB`/`SHUFB`/`FMS`/`FNMS`/`MPY*`/compares/shifts/rotates/bitwise/`FREST`/`FRSQEST`/`RCHCNT`.
- [x] **M3 — ELF64 PowerPC64 Homebrew Loader & Browser Hookup** (`407fac3` + Phase 3): `wasm/loader/elf_loader.*` exported via `rpcs3_wasm_load_elf` (`_malloc`/`_free`/`HEAPU8`) and wired directly into `web/js/app.js` file picker + TTY dock tab. Explicit encrypted `SELF` rejection (`-2`).
- [x] **M4 — LV2 Kernel Expansion** (`407fac3` + Phase 3): Process, mutexes, semaphores, **condition variables (`sys_cond_*` 105–109)**, timers/timebase (`79.8 MHz`), memory allocation, TTY, and **VFS file I/O (`sys_fs_open`/`read`/`write`/`close` 801–804)**.
- [x] **M5 — RSX WGSL Control Flow & AudioWorklet Hookup** (`61b23f2`): Added `DPH`, `DST`, `SSG`, `LIT`, `IF`/`ELSE`/`ENDIF` structural control flow to `rsx_shader_translator.*`, wired `AudioWorkletProcessor` into `web/js/audio_manager.js`.
- [x] **M6 — LV2 Threads/Event Queues, VFS Mount Export, Audio Pump & WebGPU Pipeline Hookup** (`2218c2a`): Added `SYS_PPU_THREAD_*` (41, 44, 45, 52), `SYS_EVENT_QUEUE_*` (128–131), `rpcs3_wasm_mount_vfs_file`, `pullAudioFrames()`, `initPipeline()`/`renderFrame()`, and browser loop integration.
- [x] **M7 — LV2 Event Ports/Drain, RSX NV4097 Diagnostics & OPFS Boot Hydration** (`c53c96e`): Added `SYS_EVENT_QUEUE_DRAIN` (`133`), `SYS_EVENT_PORT_*` (`134`, `138`–`140`), `RsxCommandProcessor::UnhandledMethods()`, `StorageManager.readFile()`, and automatic `/dev_hdd0/` boot hydration.
- [x] **M8 — LV2 VFS Stat/Fstat/Unlink/Lseek & RSX/CPU Telemetry Exports** (`29e2074`): Verified upstream syscall IDs (`808`, `809`, `814`, `818`) in `rpcs3/Emu/Cell/lv2/lv2.cpp`; exported `rpcs3_wasm_rsx_submit_cmd`, `rpcs3_wasm_rsx_get_draws_issued`, `rpcs3_wasm_rsx_get_unhandled_count`, `rpcs3_wasm_ppu_get_executed`, `rpcs3_wasm_spu_get_executed`.
- [x] **M9 — 0.7.0 Integration Step 1 (PPU FPU, 10 SPU Opcodes, WebGPU Multi-Draw & Concurrent Pthreads Test)** (`4d2e447`): Added PPU `FRES`/`FRE`/`FRSQRTE`/`FCTIW`/`FCTID`/`MFFS`/`MTFSF`, SPU `ABSDB`/`AVGB`/`GBH`/`GBB`/`CGTB`/`CNTB`/`CLGTB`/`FESD`/`FRDS`/`CEQB` (verified in `SPUOpcodes.h`), `WebGpuRenderer` buffers/textures/depth/multi-draw/resource cleanup, and real 2-thread `std::thread` PPU execution test.
- [x] **M10 — 0.7.0 Integration Step 2 (LV2 Deadlock/Priority/Thread-Safety & RSX Draw-List Bridge)** (`ccd908b`): Corrected syscall `41` to `_sys_ppu_thread_exit`, added `46`/`47`/`48`/`53`, `CELL_EDEADLK` deadlock detection, `std::mutex` guarding `HandleSyscall`, exported RSX draw-list/clear-color WASM bridge, and wired `consumeRsxDraws()` + `getRsxClearColor()` into `app.js`.
- [x] **M11 — 0.8.0 Integration Step 1 (Fine-Grained LV2 Blocking Sync & AudioWorklet PCM Verification)** (`0.8.0-wasm`): Replaced global LV2 mutex with 6 fine-grained locks + `std::condition_variable` wait/wakeup + `CELL_ETIMEDOUT` timeouts + per-thread caller TID; added `AudioBridge::PushTestTone()` & audio telemetry exports; verified cross-thread event-port wakeup, 2-thread LV2 mutex contention, and non-silent 440Hz PCM round-trip.

## Next Tasks (Resume Point)
1. **Upstream Interpreter Parity (Phase A)**: Close remaining gaps between `wasm/cpu/{ppu,spu}_interpreter.cpp` (`1,266` / `530` LOC) and upstream `rpcs3/Emu/Cell/{PPU,SPU}Interpreter.cpp` (`7,915` / `3,363` LOC) with native RPCS3 test vectors.
2. **LV2 Guest Thread Execution (Phase B)**: Spawn real Emscripten Pthreads for `sys_ppu_thread_create`, blocking cond/mutex/event-queue waits, and deadlock detection.
3. **RSX → WebGPU End-to-End Draw Translation (Phase C)**: Translate C++ `RsxCommandProcessor` recorded draw lists, bind groups, textures, depth/stencil, and blend state directly into `WebGpuRenderer.renderDraws()`.
4. **PRX/SELF & HLE Integration (Phase D)**: Add PRX relocation/import stub resolution (while continuing to reject encrypted SELF without DRM bypass).
5. **Playwright WebGPU E2E (Phase F)**: Add Playwright browser E2E test suite verifying `crossOriginIsolated`, `SharedArrayBuffer`, live Canvas draw screenshots, AudioWorklet playback, and OPFS/IndexedDB persistence.
