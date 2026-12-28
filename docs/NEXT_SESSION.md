# Next Session Resume Guide

Current HEAD: `0.13.0-wasm` (branch `main`, base `bc125b0`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed in `0.13.0-wasm`
- **SPU Mailbox, Signal Channels & List DMA (`wasm/cpu/spu_interpreter.{h,cpp}`)**:
  - `SPU_RdSigNotify1`/`2` (`3`, `4`), `SPU_WrOutMbox` (`28`), `SPU_RdInMbox` (`29`) wired into `RCHCNT`/`RDCH`/`WRCH`.
  - `MFC_GETL_CMD`/`PUTL_CMD` (and B/F variants) scatter/gather List DMA with strict bounds checks and zero-size entry fault rejection.
- **PRX Lifecycle & Export Resolution (`wasm/loader/prx_loader.{h,cpp}`)**:
  - `PrxModuleState` (`Unloaded`/`Loaded`/`Initialized`/`Finalized`), `ResolveExport()`, `InitializeModule()`, `FinalizeModule()`, `init_entry`/`fini_entry`.
- **RSX WebGPU State Parity (`web/js/webgpu_renderer.js`)**:
  - `createUniformBuffer()`/`updateUniformBuffer()` (256-byte aligned), pipeline cache extended for `topology`/`cullMode`/`frontFace`/`depthCompare`/`stencilTest`/`colorWriteMask`, `setStencilReference()`.
- **Full Runtime Integration Test**:
  - `test_phase13_full_runtime_integration()` verified end-to-end (**284 ST / 291 PT C++ tests, 51 JS tests**, 0 C++ warnings).

## Concrete Next Tasks (Resume Point)
1. **Upstream PPU/SPU Parity Expansion**: Add remaining integer halfword/byte (`SFH`/`AH`/`MPYHH`/`SUMB`/`FSM`), FPU rounding/NaN/Inf edge cases, and atomic `GETLLAR`/`PUTLLC` DMA.
2. **PRX Init/Fini Guest Execution**: Dispatch real `PpuInterpreter` calls to resolved `module_start`/`module_stop` guest entry points.
3. **Playwright Chromium E2E**: Install Playwright + Chromium in CI/dev environment and capture real WebGPU Canvas screenshots, `crossOriginIsolated`, `SharedArrayBuffer`, AudioWorklet, and OPFS persistence evidence.
4. **Commercial Game Compatibility Tracking**: Test legally obtained unencrypted homebrew ELFs/PRXs and record boot/CPU/GPU/audio results.

## Known Limitations
- Playwright is not installed in the sandbox environment; live WebGPU screenshots and AudioWorklet speaker output remain unverified here.
- Commercial PS3 game booting has not been tested or claimed complete.
