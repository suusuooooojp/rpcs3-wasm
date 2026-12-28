# Changelog

## [0.2.0-wasm] — 2026-12-28
### Added
- **MemoryBudget**: Added **95% allocation throttle threshold** (`kMemoryThrottleThreshold = 2,185,000,000` B, `MemoryStatus::Throttle95`) in C++ and JS `MemoryMonitor`.
- **PPU Interpreter**: Added CR logical ops (`MCRF`, `CRAND`, `CROR`, `CRXOR`, `CRNAND`, `CRNOR`, `CRANDC`, `CRORC`, `CREQV`), 64-bit rotates (`RLDICL`, `RLDICR`, `RLDIC`, `RLDIMI`, `RLDCL`, `RLDCR`), atomic LL/SC (`LWARX`/`STWCX.`, `LDARX`/`STDCX.`), `CNTLZW`/`CNTLZD`, sign extension (`EXTSB`/`EXTSH`/`EXTSW`), byte-reverse & indexed loads/stores, update loads/stores, extended FPU, and extended VMX SIMD128 ops.
- **SPU Interpreter**: Added `SELB`, `SHUFB`, `FMS`, `FNMS`, `MPY`/`MPYU`/`MPYH`/`MPYI`, `CEQ`/`CEQI`/`CGT`/`CGTI`/`CLGT`/`CLGTI`/`FCEQ`/`FCGT`, `SHL`/`SHLI`/`ROT`/`ROTI`/`ROTM`/`ROTMI`/`SHLQBY`/`SHLQBYI`/`ROTQBY`/`ROTQBYI`, `ANDC`/`ORC`/`NAND`/`NOR`/`EQV`/`CLZ`, `FREST`/`FRSQEST`, `RCHCNT`, and `SPU_WrEventAck`.
- **ELF64 Loader**: Added `wasm/loader/elf_loader.h/.cpp` for big-endian `EM_PPC64` homebrew ELF loading with PS3 OPD resolution and explicit encrypted `SELF` rejection.
- **LV2 Kernel**: Added `sys_process_getpid`, `sys_process_get_sdk_version`, mutexes, semaphores, `sys_memory_allocate`/`free`/`get_user_memory_size`, `sys_time_get_timebase_frequency` (79.8 MHz), and `sys_timer_*` stubs.
- **AudioWorklet**: Added `web/js/audio_worklet_processor.js` ring buffer processor.
- **Benchmarks & Docs**: Added `docs/ROADMAP.md`, `docs/TEST_RESULTS.md`, and `CHANGELOG.md`.

### Fixed
- Fixed a **use-after-free** in `MemoryBudget` by adding `UnregisterEvictionCallback()` and invoking it in `PpuInterpreter`, `RsxBufferManager`, `RsxTextureManager`, and `RsxPipelineCache` destructors.

## [0.1.0-wasm] — 2026-12-28 (`6c56892`)
- Initial `rpcs3-wasm` port based on pinned RPCS3 commit `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`.
