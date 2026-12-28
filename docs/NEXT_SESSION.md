# Next Session Resume Guide

Current HEAD: `0.12.0-wasm` (branch `main`, base `fc1ab78`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.12.0-wasm`
- **SPU Thread Group Runtime Integration (`wasm/lv2/lv2_bridge.{h,cpp}`)**:
  - `Lv2SpuThread` owns an independent `SpuInterpreter` (256 KiB LS + 128 GPRs + MFC DMA) attached to shared PPU guest memory.
  - Added exact upstream syscalls: `165` (`get_exit_status`), `166` (`set_argument`), `172` (`initialize`), `181` (`write_ls`), `182` (`read_ls`).
  - Wired concurrent `std::thread` execution under Emscripten Pthreads (cooperative fallback on single-thread) into `173` (`group_start`), blocking `spu_cv_` wait & lock-free join into `178` (`group_join`), and safe teardown into `171` (`group_destroy`), `Reset()`, and `~Lv2Bridge()`.
  - Added `test_phase12_spu_thread_groups_and_mfc()` verifying 2 SPU threads (`AI`/`STQD`/`STOP`), distinct exit statuses (`0x11`, `0x22`), `MFC_GET_CMD`/`MFC_PUT_CMD` DMA round-trip, out-of-bounds LS/EA faults, and zero leaked workers.
  - Verification: **257 ST / 264 PT C++ tests passing**, **51 JS tests passing**, 0 C++ compiler warnings.

## Concrete Next Tasks (Resume Point)
1. **Upstream PPU/SPU Parity Matrix**: Classify instructions against `rpcs3/Emu/Cell/{PPU,SPU}Interpreter.cpp` and expand remaining instructions with boundary/special-value tests.
2. **PRX/HLE Runtime Execution Integration**: Add PRX module init/fini invocation and export-table lookup from PPU guest calls.
3. **Playwright Browser E2E**: Install Playwright + Chromium in CI/dev environment and capture real browser WebGPU Canvas screenshots, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence evidence.
4. **RSX WebGPU State Parity**: Expand uniform buffers, stencil ops, viewport/scissor mapping, and full render-state tracking.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
