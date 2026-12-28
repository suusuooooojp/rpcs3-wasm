# Next Session Resume Guide

Current HEAD: `0.8.0-wasm` (branch `main`, base `ccd908b`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.8.0-wasm`
- **Phase A (Fine-Grained LV2 Locking & Blocking Wait/Wakeup)** in `wasm/lv2/lv2_bridge.{h,cpp}`:
  - Replaced single coarse global `mu_` with 6 fine-grained mutexes (`threads_mu_`, `sync_mu_`, `eq_mu_`, `mem_mu_`, `vfs_mu_`, `diag_mu_`) + `std::condition_variable` (`sync_cv_`, `eq_cv_`).
  - Added per-thread `SetCurrentThreadId` / `CurrentThreadId` for accurate mutex ownership & `CELL_EDEADLK` detection across Pthreads.
  - Added real blocking wait + wakeup + bounded timeout (`CELL_ETIMEDOUT = 0x8001000B`) on `SYS_MUTEX_LOCK` (`102`), `SYS_SEMAPHORE_WAIT` (`92`), `SYS_COND_WAIT` (`107`), and `SYS_EVENT_QUEUE_RECEIVE` (`130`).
  - Verified cross-thread `event_queue_receive` woken by `event_port_send` and 2-thread LV2 mutex contention under Emscripten Pthreads (10 cores).
- **Phase E (Real AudioWorklet PCM Telemetry & Test Tone)** in `wasm/audio/audio_bridge.{h,cpp}`, `wasm/wasm_exports.cpp`, `web/js/audio_worklet_processor.js`:
  - Added `AudioBridge::PushTestTone(freq_hz, num_frames, amplitude)` and exported `rpcs3_wasm_push_test_tone`, `rpcs3_wasm_get_audio_available`, `rpcs3_wasm_get_audio_underruns`, `rpcs3_wasm_get_audio_overruns`.
  - Verified non-silent 440Hz stereo sine PCM wave pulled from WASM into JS (`HEAPF32`).
  - Added overrun tracking and periodic stats posting in `web/js/audio_worklet_processor.js`.

## Concrete Next Tasks (Resume Point)
1. **Guest PPU Thread Spawner (Phase B)**: Spawn real Emscripten Pthreads directly inside `sys_ppu_thread_start` (`53`) with independent `PpuState` + guest stack region, executing guest PowerPC bytecode concurrently against shared main memory.
2. **WebGPU Bind Groups & Depth/Blend Render State (Phase D)**: Extend `WebGpuRenderer.renderDraws()` to bind real `GPUBindGroup` textures/uniforms and honor `depthTest`/`depthWrite`/`blendEnable` pipeline variants.
3. **Upstream PPU/SPU Parity (Phase C)**: Continue extracting opcode test vectors from `rpcs3/Emu/Cell/{PPU,SPU}Interpreter.cpp` and expand remaining instructions.
4. **Playwright E2E Suite (Phase F)**: Install Playwright + Chromium in CI/dev environment and add real browser WebGPU Canvas screenshot, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence E2E tests.
5. **PRX / HLE Module Foundation (Phase G)**: Add non-encrypted PRX section parsing, relocation, and HLE import registry (continuing to reject encrypted SELF with `-2`).

## Known Limitations
- Playwright is not installed in the sandbox environment; real browser WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
