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
- [x] **M6 — LV2 Threads/Event Queues, VFS Mount Export, Audio Pump & WebGPU Pipeline Hookup** (`0.4.0-wasm`): Added `SYS_PPU_THREAD_*` (41, 44, 45, 52), `SYS_EVENT_QUEUE_*` (128–131), `rpcs3_wasm_mount_vfs_file`, `pullAudioFrames()`, `initPipeline()`/`renderFrame()`, and browser loop integration.

## Next Tasks (Resume Point)
1. **Upstream Interpreter Parity**: Import remaining PowerPC / SPU instruction edge cases directly from `rpcs3/Emu/Cell/PPUInterpreter.cpp` and `SPUInterpreter.cpp` with native parity test vectors.
2. **Real Emscripten Pthreads Thread Execution**: Execute spawned `SYS_PPU_THREAD_CREATE` threads concurrently on WebAssembly Pthreads and wire real event-queue push/blocking wakeup.
3. **RSX Command-to-WebGPU Execution**: Feed `RsxCommandProcessor` draw lists, vertex/index buffers, and textures directly into `webgpu_renderer.js` render passes (beyond the base pipeline hookup).
4. **OPFS Persistence Sync**: Hydrate persisted OPFS `/dev_hdd0/` files automatically into `Lv2Bridge::MountFile` on boot.
5. **Playwright WebGPU E2E**: Add real browser screenshot comparison & `crossOriginIsolated` verification in CI.
