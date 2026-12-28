# Roadmap — rpcs3-wasm

Base repository: `suusuooooojp/rpcs3-wasm` (Branch: `main`)  
Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`

## Completed Milestones
- [x] **M0 — Repository & CI Foundation** (`6c56892`): Emscripten 7.0.5 CMake/Ninja build, SIMD128, Pthreads & single-thread builds, GitHub Actions CI green on both targets.
- [x] **M1 — Memory Budget Manager**: Strict `2,300,000,000` byte cap with 80% warning, 90% LRU eviction, **95% allocation throttle**, 100% safe stop, destructor callback unregistration (fixed use-after-free).
- [x] **M2 — PPU / SPU Interpreter Expansion**:
  - PPU: Added CR logical ops (`MCRF`/`CRAND`/`CROR`/`CRXOR`/etc.), 64-bit rotates (`RLDICL`/`RLDICR`/`RLDIC`/`RLDIMI`/`RLDCL`/`RLDCR`), atomic LL/SC (`LWARX`/`STWCX.`/`LDARX`/`STDCX.`), `CNTLZW`/`CNTLZD`, sign extension (`EXTSB`/`EXTSH`/`EXTSW`), byte-reverse & indexed loads/stores (`LWBRX`/`STWBRX`/`LHBRX`/`STHBRX`/`LBZX`/`LHZX`/`LHAX`/`LDX`/`STBX`/`STHX`/`STDX`), update loads/stores, extended FPU (`FSQRT`/`FSQRTS`/`FSEL`/`FRSP`/`FCTIWZ`/`FCTIDZ`/`FCFID`/`FNEG`/`FABS`/`FNABS`), and VMX SIMD128 (`VMAXFP`/`VMINFP`/`VSLW`/`VSRW`/`VANDC`/`VNOR`/`VCMPEQFP`/`VCMPGTFP`/`VSEL`/`VSPLTW`).
  - SPU: Added `SELB`, `SHUFB`, `FMS`, `FNMS`, `MPY`, `MPYU`, `MPYH`, `MPYI`, `CEQ`/`CEQI`, `CGT`/`CGTI`, `CLGT`/`CLGTI`, `FCEQ`, `FCGT`, `SHL`/`SHLI`, `ROT`/`ROTI`/`ROTM`/`ROTMI`, `SHLQBY`/`SHLQBYI`, `ROTQBY`/`ROTQBYI`, `ANDC`/`ORC`/`NAND`/`NOR`/`EQV`, `CLZ`, `FREST`, `FRSQEST`, `RCHCNT`, `SPU_WrEventAck`.
- [x] **M3 — ELF64 PowerPC64 Homebrew Loader**: `wasm/loader/elf_loader.*` supporting big-endian `EM_PPC64`, `PT_LOAD` mapping, PS3 OPD resolution, and explicit encrypted `SELF` rejection.
- [x] **M4 — LV2 Kernel Expansion**: Added process (`getpid`, `get_sdk_version`), mutexes (`create`/`destroy`/`lock`/`trylock`/`unlock`), semaphores (`create`/`destroy`/`wait`/`trywait`/`post`), timers/timebase (`79.8 MHz`), memory (`allocate`/`free`/`get_user_memory_size`), and TTY read/write.
- [x] **M5 — AudioWorklet Processor**: Added `web/js/audio_worklet_processor.js` ring buffer processor.

## Next Tasks (Resume Point)
1. **Upstream Interpreter Bridge**: Map and incrementally import remaining opcodes directly from `rpcs3/Emu/Cell/PPUInterpreter.cpp` and `rpcs3/Emu/Cell/SPUInterpreter.cpp` with native RPCS3 parity test vectors.
2. **RSX WebGPU Live Rendering**: Expand `rsx_shader_translator.cpp` control flow & full NV4097 register decoding; run Playwright WebGPU canvas draw verification on real Chrome/Edge.
3. **AudioWorklet Integration**: Wire `web/js/audio_worklet_processor.js` into `AudioManager` and stream resampled frames from WASM `AudioBridge`.
4. **LV2 Filesystem & Threading**: Add `sys_fs_*` routed to OPFS/IndexedDB and `sys_ppu_thread_create`/`join` over Emscripten Pthreads.
5. **ELF Loader Browser Hookup**: Connect `Elf64Loader` via `wasm_exports.cpp` to `web/js/app.js` file picker so uploaded unencrypted homebrew ELFs boot directly in the browser.
6. **Headless Browser E2E**: Add Playwright tests verifying `crossOriginIsolated === true`, WASM load completion, Memory Monitor updates, and UI screenshot diffing.
