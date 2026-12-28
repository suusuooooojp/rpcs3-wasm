# Next Session Resume Guide

Current HEAD: `0.9.0-wasm` (branch `main`, base `8d3990d`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.9.0-wasm`
- **Real Guest PPU Thread Execution**:
  - `PpuInterpreter::AttachExternalMemory(ptr, size)` for zero-copy shared guest memory across threads.
  - `Lv2Bridge` `GuestThreadRunner`, `SetGuestThreadRunner()`, `ActiveGuestThreadCount()`, dedicated 64 KiB stacks on `sys_ppu_thread_start` (`53`), real `std::thread` execution under Emscripten Pthreads (cooperative fallback on single-thread), blocking `threads_cv_` join on `sys_ppu_thread_join` (`44`), and clean teardown in `Reset()`/`~Lv2Bridge()`.
  - Verified with `test_phase9_guest_ppu_threads_and_shared_mem()` (two guest PowerPC64 programs writing `105` & `207` to shared guest memory and exiting via `sc 41`).
- **WebGPU Pipeline Cache, Depth/Blend State & Texture Bind Groups**:
  - `WebGpuRenderer.getOrCreatePipeline(state)`, `createSampler()`, `createTextureBindGroup()`.
  - `renderDraws()` attaches `depthStencilAttachment` when needed, switches cached pipelines per draw, and binds `d.bindGroup`.

## Concrete Next Tasks (Resume Point)
1. **Playwright E2E Suite**: Install Playwright + Chromium in CI/dev environment and add real browser WebGPU Canvas screenshot, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence E2E tests.
2. **PRX / HLE Module Foundation**: Add non-encrypted PRX section parsing, relocation, symbol/import/export resolution, and HLE module registry (continuing to reject encrypted SELF with `-2`).
3. **Upstream PPU/SPU Parity**: Extract opcode test vectors from `rpcs3/Emu/Cell/{PPU,SPU}Interpreter.cpp` and expand remaining instructions.
4. **SPU Thread Groups**: Connect `SpuInterpreter` into LV2 `sys_spu_thread_group_*` syscalls with real concurrent execution.
5. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results in a compatibility matrix.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
