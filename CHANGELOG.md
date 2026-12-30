## [2.00.0-wasm] — 2026-12-30
- **Phase D Closing Milestone — `RsxPipelineCache` Fix, Input/Cache Conformance & Final Architecture Audit (`1.85–2.00.0-wasm`)**:
  - **RSX Bug Fix (`1.90`)**: Fixed `RsxPipelineCache::Insert()` in `wasm/graphics/rsx_webgpu/rsx_pipeline_cache.cpp` to look up `existing` before checking `cache_.size() >= kMaxEntries`, preventing unnecessary `EvictLRU()` eviction on in-place key updates at capacity.
  - **Conformance (`1.90`)**: Added `test_phase190_input_and_pipeline_cache_conformance()` verifying `InputBridge` multi-pad isolation, pressed/released edges, rumble bounds, `DisconnectAll()`, and `RsxPipelineCache` hit/miss counters, `PipelineKey::ComputeHash()` sensitivity, LRU eviction, in-place replacement without eviction, and `Clear()`.
  - **Phase D Final Audit (`2.00`)**: Added `test_phase200_final_architecture_audit()` integrating cross-subsystem checks for PPU (`MTFSB1`/`MTFSB0`, `RunBasicBlock`), SPU (`SPU_EVENT_TM`, signal OR mode), HLE (`>= 150` unique NIDs), RSX (unified container detection & ASCII string blitter), and encrypted `SCE\0` rejection (no DRM bypass).
  - **Scope Note**: Completes Phase A–D milestones for core unencrypted PS3 ELF/homebrew architecture parity (`12,480 LOC`), **not** full commercial PS3 game compatibility or 100% parity with upstream RPCS3.
- **Verified**: ST C++ **1201 passed, 0 failed** (`PPU 32.26 MIPS, SPU 30.79 MIPS`, **0 ST warnings**); PT C++ **1208 passed, 0 failed** (`PPU 36.77 MIPS, SPU 26.32 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings** (`ver="2.00.0-wasm"`, `selfRc=-2`).

## [1.80.0-wasm] — 2026-12-30
- **Phase D — `AudioBridge` Master Volume Fix & RSX LRU Eviction Conformance (`1.76–1.80.0-wasm`)**:
  - **Audio Bug Fix (`1.80`)**: Fixed `AudioBridge::PullFrames()` in `wasm/audio/audio_bridge.cpp` so resampled stereo output samples are properly scaled by `master_volume_` (previously stored and clamped by `SetMasterVolume()` but never applied during playback).
  - **Conformance (`1.80`)**: Added `test_phase180_audio_volume_and_lru_eviction()` verifying `master_volume_` scaling/muting/clamping (`[0.0, 1.0]`) and `RsxTextureManager::EvictLRU()` oldest-first eviction + clean re-upload.
- **Verified**: ST C++ **1172 passed, 0 failed** (`PPU 33.64 MIPS, SPU 27.59 MIPS`, **0 ST warnings**); PT C++ **1179 passed, 0 failed** (`PPU 35.92 MIPS, SPU 28.03 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.75.0-wasm] — 2026-12-30
- **Phase D Kickoff — Cross-Subsystem Conformance Audit & Zero-Warning ST Build (`1.71–1.75.0-wasm`)**:
  - **Conformance Audit (`1.75`)**: Added `test_phase175_conformance_audit()` verifying PPU/SPU reset & context-switch invariants (`bb_hits_`, `hot_blocks_detected`, `decrementer_running`, LL/SC reservation clearing), HLE unique NID floor (`>= 150`), `RsxTextureManager::Clear()` byte/entry accounting, and `kMemoryLimitBytes <= 2.3 GB`.
  - **Code Quality (`1.75`)**: Fixed `-Wmissing-field-initializers` warning for `Lv2Thread::name` in `wasm/lv2/lv2_bridge.cpp` (achieving **0 warnings** in the ST WASM build).
  - **Roadmap (`1.75`)**: Recorded measured Phase D baseline (`12,479 LOC` up from `10,849 LOC` at `1.00.0-wasm`) in `docs/COMPATIBILITY_ROADMAP_V2.md`.
- **Verified**: ST C++ **1161 passed, 0 failed** (`PPU 32.25 MIPS, SPU 27.60 MIPS`); PT C++ **1168 passed, 0 failed** (`PPU 35.96 MIPS, SPU 26.39 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.70.0-wasm] — 2026-12-30
- **Phase C Closing Milestone — Unified Image Container Auto-Detector & Asset Dispatcher (`1.66–1.70.0-wasm`)**:
  - **RSX / Assets (`1.70`)**: Added `RsxTextureManager::ImageContainer`, `DetectImageContainer()` (PNG, JPEG, BMP, TGA, DDS, Unknown), and `DecodeContainerToRgba8()` auto-dispatching BMP, TGA, and DDS base levels into RGBA8.
  - **Regression (`1.70`)**: Added `test_phase170_phase_c_close()` covering all 5 container signatures, auto-dispatched TGA decode, and truncated `<64B` encrypted `SCE\0` rejection (`IsSelfMagic` + `!success` + `is_encrypted_self`, no DRM bypass).
- **Verified**: ST C++ **1152 passed, 0 failed** (`PPU 33.94 MIPS, SPU 28.70 MIPS`); PT C++ **1159 passed, 0 failed** (`PPU 36.21 MIPS, SPU 25.10 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.65.0-wasm] — 2026-12-30
- **Phase C — DDS Container Header Parser & Base-Level Decoder (`1.61–1.65.0-wasm`)**:
  - **RSX / Assets (`1.61`)**: Added `RsxTextureManager::ParseDdsHeader()` (`DdsHeaderInfo`) and `DecodeDdsBaseToRgba8()` supporting `DXT1`, `DXT2`/`DXT3`, `DXT4`/`DXT5`, and uncompressed 32-bit `A8R8G8B8` DDS containers (`"DDS "` magic, `dwSize=124`, mipmap count clamping, strict payload bounds & FourCC validation) dispatching directly into our existing CPU block decoders.
- **Verified**: ST C++ **1144 passed, 0 failed** (`PPU 33.88 MIPS, SPU 29.73 MIPS`); PT C++ **1151 passed, 0 failed** (`PPU 36.13 MIPS, SPU 27.55 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.60.0-wasm] — 2026-12-30
- **Phase C — Pure-C++ 24/32-bit TGA Decoder & 150-NID HLE Registry Milestone (`1.56–1.60.0-wasm`)**:
  - **RSX / Assets (`1.56`)**: Added `RsxTextureManager::ParseTgaHeader()` (`TgaHeaderInfo`) and `DecodeTgaToRgba8()` supporting uncompressed true-color (`image_type=2`) 24-bit BGR and 32-bit BGRA TGAs, bottom-up & top-down (`0x20` descriptor bit), ID field offset, and strict rejection of RLE/unsupported types.
  - **HLE (`1.57`)**: Registered 12 additional NIDs across `cellPngDec` (`SetParameter`, `DecodeData`), `cellJpgDec` (`Open`, `SetParameter`, `DecodeData`), `cellFont` (`SetScalePixel`, `RenderCharGlyphImage`), `cellGame` (`DataCheck`, `GetParamString`, `GetParamInt`), `cellSysutil` (`GetSystemParamString`), and `cellGcmSys` (`GetCurrentField`) — reaching **150 unique (module, NID) entries / 30 modules** (audited 3 legacy duplicate registrations in `prx_loader.cpp`).
- **Verified**: ST C++ **1138 passed, 0 failed** (`PPU 33.98 MIPS, SPU 39.79 MIPS`); PT C++ **1145 passed, 0 failed** (`PPU 34.25 MIPS, SPU 27.26 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.55.0-wasm] — 2026-12-30
- **Phase C — Pure-C++ 24/32-bit BMP Decoder & Media/Font HLE NID Expansion (`1.51–1.55.0-wasm`)**:
  - **RSX / Assets (`1.51`)**: Added `RsxTextureManager::ParseBmpHeader()` (`BmpHeaderInfo`) and `DecodeBmpToRgba8()` supporting uncompressed `BI_RGB` 24-bit BGR and 32-bit BGRA BMPs, bottom-up & top-down (negative height) rows, 4-byte row padding, and overflow-safe bounds checks.
  - **HLE (`1.52`)**: Registered 4 additional NIDs in `HleModuleRegistry` (`cellPngDecReadHeader` `0x9CCDCC95`, `cellJpgDecReadHeader` `0x6D9EBCCF`, `cellFontOpenFontset` `0xA83D6D90`, `cellFontCloseFont` `0x26D0E860` — **142 NIDs / 30 modules**).
- **Verified**: ST C++ **1128 passed, 0 failed** (`PPU 33.53 MIPS, SPU 27.43 MIPS`); PT C++ **1135 passed, 0 failed** (`PPU 36.08 MIPS, SPU 25.51 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.50.0-wasm] — 2026-12-29
- **Phase C Midpoint — Multi-Line ASCII Text Blitter & SPU `RunBasicBlock` (`1.46–1.50.0-wasm`)**:
  - **RSX / Font Groundwork (`1.46`)**: Added `RsxTextureManager::RasterizeAsciiStringRgba8()` wrapping `RasterizeAsciiGlyphRgba8()` with newline advance (9 px line height), horizontal/vertical clip bounds, and drawn-glyph count return.
  - **SPU Tiered Execution (`1.47`)**: Added `SpuInterpreter::RunBasicBlock(uint64_t max_instructions)` mirroring `PpuInterpreter::RunBasicBlock()`, stopping at control-flow changes, stop/trap, or instruction cap while recording `bb_hits_` entries.
- **Verified**: ST C++ **1119 passed, 0 failed** (`PPU 34.02 MIPS, SPU 30.54 MIPS`); PT C++ **1126 passed, 0 failed** (`PPU 35.94 MIPS, SPU 27.45 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.45.0-wasm] — 2026-12-29
- **Phase C — 8×8 ASCII Bitmap Font Rasterizer & PPU `RunBasicBlock` Helper (`1.41–1.45.0-wasm`)**:
  - **RSX / Font Groundwork (`1.41`)**: Added `RsxTextureManager::RasterizeAsciiGlyphRgba8()` (compact 64-glyph 8×8 bitmap table for `0x20..0x5F` with lowercase folding to uppercase, stride validation, transparent background preservation).
  - **PPU Tiered Execution (`1.42`)**: Added `PpuInterpreter::RunBasicBlock(uint64_t max_instructions)` executing straight-line instructions until a control-flow change, trap, or instruction cap while recording basic-block entry counts into `bb_hits_`.
- **Verified**: ST C++ **1113 passed, 0 failed** (`PPU 31.66 MIPS, SPU 31.24 MIPS`); PT C++ **1120 passed, 0 failed** (`PPU 36.32 MIPS, SPU 27.84 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.40.0-wasm] — 2026-12-29
- **Phase C — Pure-C++ JPEG SOF0/SOF2 Header Parser & SPU Hot Basic-Block Profiler (`1.36–1.40.0-wasm`)**:
  - **RSX / Assets (`1.36`)**: Added `RsxTextureManager::ParseJpegHeader()` (`JpegHeaderInfo` — validates `SOI`, skips metadata/fill/standalone markers, rejects early `EOI`/`SOS`, and extracts `SOF0` baseline / `SOF2` progressive dimensions, precision, and component count).
  - **SPU Tiered Execution Groundwork (`1.37`)**: Added 4 KiB direct-mapped basic-block hit table (`bb_hits_[1024]`, `kHotBlockThreshold = 64`, `BasicBlockHitCount()`, `hot_blocks_detected`) updated on control-flow transitions inside `SpuInterpreter::Run()` and cleared on `Reset()`.
- **Verified**: ST C++ **1105 passed, 0 failed** (`PPU 32.24 MIPS, SPU 28.39 MIPS`); PT C++ **1112 passed, 0 failed** (`PPU 35.94 MIPS, SPU 25.11 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.35.0-wasm] — 2026-12-29
- **Phase C Kickoff — Pure-C++ PNG IHDR/CRC-32 Parser & PPU Hot Basic-Block Profiler (`1.31–1.35.0-wasm`)**:
  - **RSX / Assets (`1.31`)**: Added `RsxTextureManager::ComputeCrc32()` (IEEE 802.3 CRC-32) and `RsxTextureManager::ParsePngHeader()` (`PngHeaderInfo` — validates 8-byte PNG signature, `IHDR` length=13, non-zero dimensions, and CRC-32).
  - **PPU Tiered Execution Groundwork (`1.32`)**: Added 4 KiB direct-mapped basic-block hit table (`bb_hits_[1024]`, `kHotBlockThreshold = 64`, `BasicBlockHitCount()`, `hot_blocks_detected`) updated on control-flow transitions inside `PpuInterpreter::Run()` and cleared on `ClearDecodeCache()`/`Reset()`.
- **Verified**: ST C++ **1097 passed, 0 failed** (`PPU 30.92 MIPS, SPU 19.60 MIPS`); PT C++ **1104 passed, 0 failed** (`PPU 36.04 MIPS, SPU 19.16 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.30.0-wasm] — 2026-12-29
- **Phase B Closing Milestone — PPU IEEE-754 `FPSCR` Completion (`1.26–1.30.0-wasm`)**:
  - **PPU (`1.30`)**: Added `MTFSB0` (`op=63, xo=70`) and `MTFSB1` (`op=63, xo=38`) (**253** opcode cases); synchronized `std::fesetround()` on `MTFSFI` (`crfd == 7`), `MTFSF` (`fm & 1`), `MTFSB0`, and `MTFSB1` when RN bits (`0..1`) change.
  - **PPU IEEE-754 Sticky Exceptions & `FPRF` (`1.30`)**: Updated `FDIV` and `FSQRT` to set sticky PowerPC FPSCR bits (`FX|ZX` on nonzero/0, `FX|VX|VXZDZ` on 0/0, `FX|VX|VXIDI` on ∞/∞, `FX|VX|VXSQRT` on `sqrt(neg)`) and classify `FPRF` (`bits 15..19` BE: `QNaN`/`±Inf`/`±0`/`±denorm`/`±norm`).
- **Verified**: ST C++ **1089 passed, 0 failed** (`PPU 25.81 MIPS, SPU 19.49 MIPS`); PT C++ **1096 passed, 0 failed** (`PPU 25.98 MIPS, SPU 17.49 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.25.0-wasm] — 2026-12-29
- **SPU Decrementer / Signal Modes / MFC Tag Update & RSX Format Dispatch / Mipmaps (`1.21–1.25.0-wasm`)**:
  - **SPU (`1.21`)**: Added configurable signal notification OR/overwrite modes (`SetSignal1Mode`/`SetSignal2Mode`), live decrementer ticking on `Step()` (without burning the `WRCH SPU_WrDec` write cycle) raising `SPU_EVENT_TM` (bit 5) on underflow, and `MFC_TAG_UPDATE_EVENT` (bit 0) signaling on `MFC_WrTagUpdate` (`immediate`/`any`/`all`).
  - **RSX (`1.22`)**: Added `RsxTextureManager::DecodeToRgba8()` unified dispatcher (`A8R8G8B8` with optional Morton deswizzle, `COMPRESSED_DXT1/DXT23/DXT45`, `R5G6B5`, `B8`, `G8B8`) and 2×2 box-filter `GenerateMipLevelRgba8()`.
- **Verified**: ST C++ **1076 passed, 0 failed** (`PPU 25.04 MIPS, SPU 19.06 MIPS`); PT C++ **1083 passed, 0 failed** (`PPU 27.09 MIPS, SPU 18.02 MIPS`); JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.20.0-wasm] — 2026-12-29
- **RSX BC2/BC3 & PPU Cross-Thread Reservation Epoch (`1.16–1.20.0-wasm`)**:
  - **RSX (`1.16`)**: Added CPU fallback BC2 (`DecodeDxt23ToRgba8`) and BC3 (`DecodeDxt45ToRgba8`) 4×4 block decoders on `RsxTextureManager` (completing DXT1/DXT2-3/DXT4-5 CPU decode support for WebGPU devices without native BC textures).
  - **PPU (`1.17`)**: Added striped atomic 128-byte cache-line reservation epoch table (`g_res_epochs[64]`, `PpuInterpreter::InvalidateReservationLine`) wired into `LWARX`/`LDARX`/`STWCX.`/`STDCX.` using `compare_exchange_strong` for cross-thread Pthreads correctness.
- **Verified**: ST C++ **1056 passed, 0 failed**; PT C++ **1063 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.15.0-wasm] — 2026-12-29
- **Phase B Continuation (`1.11–1.15.0-wasm`)**:
  - **RSX (`1.11`)**: Added CPU fallback BC1/DXT1 4×4 block decoder `RsxTextureManager::DecodeDxt1ToRgba8()` (4-color opaque and 3-color + 1-bit alpha modes).
  - **PPU (`1.12`)**: Added `MFSPR PVR` (`SPR 287 = 0x00700501` Cell BE PPU) and updated `LWARX`/`LDARX`/`STWCX.`/`STDCX.` to use 128-byte Cell BE cache-line granule reservations (`addr & ~127u`).
  - **LV2 (`1.13`)**: Added `SYS_TIMER_START` (`73`), `SYS_TIMER_CONNECT_EVENT_QUEUE` (`75`), `SYS_TIMER_DISCONNECT_EVENT_QUEUE` (`76`), and `SYS_EVENT_PORT_DISCONNECT` (`135`) (**130** `case SYS_*` handlers).
  - **HLE (`1.14`)**: Upgraded `cellGcmSetTileInfo`, `cellGcmBindTile`, `cellGcmBindZcull`, and `cellGcmGetLabelAddress` with stateful PS3 RSX hardware slot bounds (`15` tiles, `8` zcull, `256` labels).
- **Verified**: ST C++ **1045 passed, 0 failed**; PT C++ **1052 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.10.0-wasm] — 2026-12-29
- **Compatibility Roadmap v2 Phase B Progress (`1.06–1.10.0-wasm`)**:
  - **PPU (`1.06`)**: Added `MFTB` (`op=31, xo=371`, `tbr=268/269`), `MFSPR`/`MTSPR` `VRSAVE` (`256`), `TBL`/`TBU` (`268`/`269`), `SYNC`/`LWSYNC`/`PTESYNC` (`598`), and `EIEIO` (`854`) (**251** opcode cases).
  - **LV2 (`1.07`)**: Added `SYS_TIME_GET_SYSTEM_TIME` (`144`) and `SYS_PRX_*` (`461–464, 480–484`) (**126** `case SYS_*` handlers).
  - **HLE (`1.08`)**: Expanded registry to **138 NIDs across 30 modules** (added `cellCamera`, `cellGem`, stateful `sceNpTrophy`, `cellL10n`, `cellMusic`, plus extended `cellGcmSys`/`cellSpurs`/`cellFs`/`cellAudio`/`cellPad`).
  - **RSX (`1.09`)**: Propagated `depth_bounds_test`, `two_sided_stencil`, `back_stencil_func`/`mask`, `line_width`, `point_size`, and `blend_color` into `PipelineKey`; added `RsxTextureManager::DeswizzleRgba8()` (Morton Z-order) and `ConvertArgbToRgba8()`.
- **Verified**: ST C++ **1029 passed, 0 failed**; PT C++ **1036 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.05.0-wasm] — 2026-12-29
- **Compatibility Roadmap v2 Phase A (`≥ 25%` Weighted Architectural Milestone)**: Created `docs/COMPATIBILITY_ROADMAP_V2.md` with measured `1.00.0-wasm` baseline (`10,849 LOC`) and executed Phases `1.01–1.04`:
  - **PPU (`1.01`)**: Added `LFIWAX` (`xo=855`), `STFIWX` (`xo=983`), `FCPSGN` (`xo=8`), `FRIN` (`xo=392`), `FRIZ` (`xo=424`), `FRIP` (`xo=456`), `FRIM` (`xo=488`).
  - **LV2 (`1.02`)**: Added stateful `SYS_EVENT_FLAG_*` (`81–88`, `AND`/`OR` + clear-pattern modes) and `SYS_RWLOCK_*` (`120–127`, shared readers / exclusive writer).
  - **HLE (`1.03`)**: Expanded registry to **>= 100 NIDs across 25 modules** (added `cellVdec`, `cellAdec`, `cellRudp`, `cellHttp`, `cellSsl`, and extended `cellAudio`/`cellPad`/`cellSaveData`/`cellPngDec`/`cellJpgDec`).
  - **RSX (`1.04`)**: Added `NV4097_SET_DEPTH_BOUNDS_TEST_ENABLE`/`MIN`/`MAX`, `NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE`, `NV4097_SET_BACK_STENCIL_FUNC`/`MASK`, `NV4097_SET_LINE_WIDTH`, and `NV4097_SET_POINT_SIZE`.
- **Verified**: ST C++ **1008 passed, 0 failed**; PT C++ **1015 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [1.00.0-wasm] — 2026-12-29
- **Milestone Release**: Added PPU `MULHD`/`SUBFE`/`ADDE`, RSX `PipelineKey` stencil mask/func_mask/ops hashing, HLE expansion to **>= 75 NIDs across 20 modules** (stateful `cellMsgDialog`, `cellOskDialog`, `cellSysCache`, extended `cellGcmSys`), and `Elf64Loader` `<64B` encrypted `SCE\0` rejection fix. Verified ST C++ (**988 passed, 0 failed**), PT C++ (**995 passed, 0 failed**), JS (**51 passed, 0 failed**), and real Chrome 159 CDP E2E (**18 passed, 0 failed, 0 warnings**).
- **Explicit Compatibility Scope**: Unencrypted PPC64 ELF64 / Homebrew runtime, SPU `SPUOpcodes.h` `199/199`, core LV2/PRX/HLE, RSX→WebGPU, and AudioBridge→AudioWorklet are implemented and verified. Encrypted `SELF`/`SPRX` (`SCE\0`) are explicitly rejected (`-2`, no DRM bypass), and this build does **not** claim full commercial PS3 game compatibility or parity with upstream RPCS3's full codebase.

## [0.90.0-wasm] — 2026-12-29
- **Integrated Release**: Completed 11 missing PPC64 indexed integer load/store instructions, stateful LV2 `SYS_TIMER_*` / `SYS_LWMUTEX_*` syscalls, HLE `cellSpurs` / `cellSync` / `cellFs` / `sysPrxForUser` NID expansion (>= 65 functions across 17 modules), and RSX `NV4097` stencil ops/masks & `blend_color` propagation. Verified ST C++ (**970 passed, 0 failed**), PT C++ (**977 passed, 0 failed**), JS (**51 passed, 0 failed**), and real Chrome 159 CDP E2E (**18 passed, 0 failed, 0 warnings**).

## [0.86.0-wasm] — [0.89.0-wasm] Summary
- `0.86.0-wasm` (`3592ede`): Added 11 PPC64 indexed integer load/store instructions (`LDUX`, `LWZUX`, `LBZUX`, `LHZUX`, `LWAX`, `LWAUX`, `LHAUX`, `STDUX`, `STWUX`, `STBUX`, `STHUX`).
- `0.87.0-wasm` (`226473f`): Added stateful LV2 `SYS_TIMER_CREATE`/`DESTROY`/`GET_INFORMATION`/`STOP` (`70,71,72,74`) and `SYS_LWMUTEX_CREATE`/`DESTROY`/`LOCK`/`TRYLOCK`/`UNLOCK` (`95–99`) + `CELL_ESRCH`.
- `0.88.0-wasm` (`62d17df`): Expanded HLE registry to >= 65 NIDs across 17 modules (`cellSpurs` stateful lifecycle, `cellSync`, extended `cellFs`, `sysPrxForUser` lwmutex helpers).
- `0.89.0-wasm` (`317bef0`): Added `NV4097_SET_BLEND_COLOR` (`0x0314`) and `NV4097_SET_STENCIL_MASK`/`FUNC_REF`/`FUNC_MASK`/`OP_FAIL`/`OP_ZFAIL`/`OP_ZPASS` (`0x037C–0x0390`) propagation in `RsxCommandProcessor` / `RsxDrawCall`.

## [0.85.0-wasm] — 2026-12-29
- **Integrated Release**: Completed stateful HLE lifecycles, PPU `SRAD`/`SRADI`/`MFOCRF` & `XER[CA]` fixes, RSX `TXL`/`TXB` WGSL binding unification & `LIT` `pow()` epsilon guard, and LV2/PRX/HLE integration tests. Verified across ST C++ (**935 passed, 0 failed**), PT C++ (**942 passed, 0 failed**), JS (**51 passed, 0 failed**), and real Chrome 159 CDP E2E (**18 passed, 0 failed, 0 warnings**).

## [0.81.0-wasm] — [0.84.0-wasm] Summary
- `0.81.0-wasm` (`9c5556f`, fix `482e7b9`): Stateful HLE lifecycle enforcement for `cellGcmSys`, `cellAudio`, `cellPad`, `cellNetCtl`, and `cellSysutil` callbacks; updated `test_phase57_hle_library_expansion` to initialize `cellPad` first.
- `0.82.0-wasm` (`fd43b86`): Added PPU `SRAD` (`op=31, xo=794`), `SRADI` (`op=31, xo9=413`), `MFOCRF` (`op=31, xo=19, bit20=1`), and `XER[CA]` updates for `SRAW`/`SRAWI`, plus unit verification for `MTOCRF`/`RLDCL`/`RLDCR`.
- `0.83.0-wasm` (`8367ba9`): Unified `RsxShaderTranslator` `TXL`/`TXB` bindings (`texN`/`sampN`) with deduplication to match `TEX`/`TXP`; guarded `LIT` `pow()` base with `1e-6`; verified `DST`/`DPH`/`SSG` and `abs`/`negate`/`saturate`.
- `0.84.0-wasm` (`c68fbbc`): Added `test_phase84_lv2_prx_hle_stateful_e2e()` covering explicit encrypted `SCE\0` rejection, LV2 syscall sequence (`SYS_TTY_WRITE`, `SYS_PROCESS_GETPID`, `SYS_TIME_GET_TIMEBASE_FREQ`, `SYS_MEMORY_ALLOCATE`), and multi-module stateful HLE lifecycles.

## [0.80.0-wasm] — 2026-12-29
- **Integrated Release**: Verified PPU/HLE/RSX expansions through Chrome 159 CDP E2E (**18 passed, 0 failed, 0 warnings**), ST C++ (**877 passed, 0 failed**), PT C++ (**884 passed, 0 failed**), and JS (**51 passed, 0 failed**).

## [0.76.0-wasm] — [0.79.0-wasm] Summary
- `0.76.0-wasm`: PPU indexed float load/store (`LFSX`/`LFSUX`/`LFDX`/`LFDUX`/`STFSX`/`STFSUX`/`STFDX`/`STFDUX`).
- `0.77.0-wasm`: PPU `SUBFZE`/`ADDZE`/`SUBFME`/`ADDME` (with `XER[CA]`/`OV`) + `op63` `MCRFS`/`MTFSFI`.
- `0.78.0-wasm`: HLE NID expansion (`cellPngDec`, `cellJpgDec`, `cellFont`, `cellNetCtl`, `cellUserInfo`, `cellSaveData` → >= 53 functions).
- `0.79.0-wasm`: RSX `shade_mode`, `fog_mode`, `vertex0_offset`/`format` propagation & WebGPU `PipelineKey` hashing.

## [0.75.0-wasm] — 2026-12-29
- **RSX Render State**: Added `NV4097_SET_POLY_OFFSET_FILL_ENABLE`/`FACTOR`/`BIAS`, `NV4097_SET_LOGIC_OP_ENABLE`, and `NV4097_SET_STENCIL_FUNC` propagation in `RsxCommandProcessor` / `RsxDrawCall`.
- **Verified**: ST C++ **859 passed, 0 failed**; PT C++ **866 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [0.71.0-wasm] — [0.74.0-wasm] Summary
- `0.71.0-wasm`: Completed ALL `SPUOpcodes.h` tables (**199/199 = 100.0%**: `MPYUI`, `STQA`/`LQA`/`STQR`/`LQR`, `BRASL`/`BRHZ`/`BRHNZ`, `FSMBI`, `ILH`).
- `0.72.0-wasm`: Added PPU float load/store with update (`LFSU`/`LFDU`/`STFSU`/`STFDU`).
- `0.73.0-wasm`: Added LV2 `SYS_PROCESS_GET_STATUS` (`2`), `SYS_PROCESS_GET_NUMBER_OF_OBJECT` (`12`), `SYS_PROCESS_GET_PARAMSFO` (`30`).
- `0.74.0-wasm`: Extended HLE core NIDs (`cellGcmSys`, `cellAudio`, `cellPad`, `cellSysutil` → >= 39 functions).

## [0.70.0-wasm] — 2026-12-29
- **Comprehensive Homebrew E2E**: Added `test_phase70_comprehensive_homebrew_e2e()` verifying PPC64 ELF64 execution, cooperative PPU context switching, SPU `op10` `CFLTS`, explicit `SCE\0` rejection, `AudioBridge`, and `InputBridge`.
- **Verified**: ST C++ **837 passed, 0 failed**; PT C++ **844 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.

## [0.61.0-wasm] — [0.69.0-wasm] Summary
- `0.61.0-wasm`: SPU upstream audit fix (`MPYA`/`FMA`/`FMS` `op4` encoding) + `op10` (`CFLTS`/`CFLTU`/`CSFLT`/`CUFLT`) + `HBRA`/`HBRR`.
- `0.62.0-wasm`: SPU DMA list stall-and-notify bit (`0x80000000`) + `MFC_GETS`/`PUTS`/`SNDSIG/B/F`.
- `0.63.0-wasm`: `Lv2Bridge` cooperative PPU thread context table (`SaveThreadContext`/`LoadThreadContext`/`SwitchThreadContext`).
- `0.64.0-wasm`: LV2 `SYS_MMAPPER_FREE_ADDRESS` (`331`), `SYS_MMAPPER_SEARCH_AND_MAP` (`337`), `SYS_MEMORY_ALLOCATE_FROM_CONTAINER` (`350`).
- `0.65.0-wasm`: VFS `SYS_FS_GET_BLOCK_SIZE` (`823`), `SYS_FS_TEST` (`834`), and savedata write/fsync/close/reopen/readback test.
- `0.66.0-wasm`: `PrxLoader` `GetExportCount`, `GetTotalRelocationsApplied`, `HasUnresolvedSymbols`.
- `0.67.0-wasm`: HLE core libraries expanded with `cellFs`, `cellResc`, and `cellGame` real NIDs.
- `0.68.0-wasm`: Cg→WGSL shader translator `SNE`, `TXL`, and `TXB` texture LOD ops.
- `0.69.0-wasm`: Integrated `RsxCommandProcessor` + `PipelineKey` + `RsxShaderTranslator` + `AudioBridge` (clamped master volume) + `InputBridge`.

## [0.60.0-wasm] — 2026-12-29
- **Multi-Homebrew Integration**: Added `test_phase60_multi_homebrew_integration()` booting 3 distinct synthetic `EM_PPC64` `ET_EXEC` ELF64 titles across PPU/LV2/VFS/SPU/RSX.
- **Verified**: ST C++ **784 passed, 0 failed**; PT C++ **791 passed, 0 failed**; JS **51 passed, 0 failed**; Chrome 159 CDP E2E **18 passed, 0 failed, 0 warnings**.
- **SPU `op11` Audit**: **140/140 (100.0%)** implemented (`missing=[]`).

## [0.51.0-wasm] — [0.59.0-wasm] Summary
- `0.51.0-wasm`: PPU/SPU opcode audit & complete SPU `op11` (`MFSPR`, `MTSPR`, `IRET`, `BISLED` → 140/140).
- `0.52.0-wasm`: PPU `SaveContext`/`RestoreContext`/`SwitchContext` with LL/SC reservation invalidation.
- `0.53.0-wasm`: SPU MFC DMA expansion (`MFC_GETB/F`, `MFC_PUTB/F`, `MFC_PUTR/B/F`, `MFC_BARRIER/EIEIO/SYNC`).
- `0.54.0-wasm`: LV2 memory containers (`324`/`325`/`343`), `SYS_MMAPPER_ALLOCATE_ADDRESS` (`330`), `SYS_MEMORY_GET_PAGE_ATTRIBUTE` (`351`).
- `0.55.0-wasm`: VFS directory & savedata syscalls (`MKDIR`/`RMDIR`/`OPENDIR`/`READDIR`/`CLOSEDIR`/`FSYNC`).
- `0.56.0-wasm`: `PrxLoader` batch import resolution, module lookup, handle listing, and truncated `SCE\0` fix.
- `0.57.0-wasm`: HLE core library expansion (`cellGcmSys`, `cellAudio`, `cellPad` NIDs).
- `0.58.0-wasm`: RSX texture unit 0, `depth_func`, and blend factor/equation propagation.
- `0.59.0-wasm`: WebGPU `PipelineKey` integration for `depth_func`, blend state, and `texture0_format`.

# Changelog

## [0.50.0-wasm] — 2026-12-29
### Released
- **Integrated Milestone Release (`0.32.0-wasm` → `0.50.0-wasm`)**: Consolidated VMX FP/pack/unpack/round/convert, SPU `op11` (**136/140, 0 mismatches**), SPU channels & double-precision FPSCR, recursive mutex & LV2 syscall expansion, PRX/ELF64 relocation expansion, stateful HLE core NID modules (`cellSysmodule`, `cellSysutil`, `sysPrxForUser`), RSX NV4097 rasterizer state, WebGPU `PipelineKey::FromDrawCall`, Cg→WGSL `SEQ`/`SGT`/`SLE`/`LRP`/`POW`, `InputBridge` edges & rumble, `MemoryBudget` preflight checks, multi-ELF homebrew integration, and RSX NOP fast path.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` (universal ST fallback) and verified PT (10-core) build cleanly at `0.50.0-wasm`.
- **Verification**: **728 ST / 735 PT C++**, **51 JS**, **18 Chrome 159 CDP E2E** passing, **0 warnings**, **SPU `op11` 136/140 audited (0 mismatches)**.
- **Limitations (explicit)**: Encrypted `SELF`/`SPRX` (`SCE\0`) are rejected with `-2` (no DRM bypass); commercial PS3 game compatibility is not claimed.

## [0.49.0-wasm] — 2026-12-29
### Changed
- **RSX Command Processor Fast Path (`wasm/graphics/rsx_webgpu/rsx_command_processor.cpp`)**: Skipped redundant `regs_` hash-map writes on `NV4097_NO_OPERATION` (`0x0100`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase49_perf_and_cache_tuning()` validating the NOP fast path (10k commands) and `RsxPipelineCache` LRU ceiling (`kMaxEntries`).
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.49.0-wasm`.
- **Verification**: **728 ST / 735 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.48.0-wasm] — 2026-12-29
### Added
- **Multi-ELF Homebrew Integration Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase48_multi_elf_integration()` synthesizing and booting a complete big-endian `EM_PPC64` `ET_EXEC` ELF64 through `Elf64Loader::LoadIntoPpu` + `PpuInterpreter` + `Lv2Bridge`, executing `SYS_PROCESS_GETPID` + `SYS_PROCESS_GETPPID` + `SYS_TTY_WRITE` (`"P48 MULTI-ELF OK\n"`) + `SYS_PROCESS_EXIT(0)`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.48.0-wasm`.
- **Verification**: **726 ST / 733 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.47.0-wasm] — 2026-12-29
### Added
- **Browser Stability & Memory Budget Monitoring (`wasm/platform/memory_budget.{h,cpp}`)**: Added `GetRemainingBytes()` and `IsWithinBudget(additional_bytes)` for safe preflight allocation checks against the 2.3 GB application ceiling.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase47_browser_stability_budget()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.47.0-wasm`.
- **Verification**: **721 ST / 728 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.46.0-wasm] — 2026-12-29
### Added
- **InputBridge Expansion (`wasm/input/input_bridge.{h,cpp}`)**: Added `ConnectedCount()`, rising/falling button edge detection (`GetPressedEdges()`, `GetReleasedEdges()`), and DualShock 3 rumble motor state (`SetRumble()`, `GetRumbleSmall()`, `GetRumbleLarge()`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase46_input_bridge_expansion()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.46.0-wasm`.
- **Verification**: **715 ST / 722 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.45.0-wasm] — 2026-12-29
### Added
- **Cg → WGSL Shader Translator Expansion (`wasm/graphics/rsx_webgpu/rsx_shader_translator.{h,cpp}`)**: Added `SEQ`, `SGT`, `SLE`, `LRP` (`mix`), and `POW` (`pow(max(...), ...)`) IR ops with WGSL emission and cache reuse.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase45_shader_translator_ops()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.45.0-wasm`.
- **Verification**: **710 ST / 717 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.44.0-wasm] — 2026-12-29
### Added
- **WebGPU Pipeline Key Expansion (`wasm/graphics/rsx_webgpu/rsx_pipeline_cache.{h,cpp}`)**: Extended `PipelineKey` with `stencil_test`, `cull_face_enable`, `cull_face`, `front_face`, `color_mask`, and `alpha_test_enable`, and added `PipelineKey::FromDrawCall()` so NV4097 rasterizer state maps deterministically into WebGPU pipeline cache entries without hash aliasing.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase44_webgpu_pipeline_key()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.44.0-wasm`.
- **Verification**: **707 ST / 714 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.43.0-wasm] — 2026-12-29
### Added
- **RSX NV4097 Rasterizer Expansion (`wasm/graphics/rsx_webgpu/rsx_types.h`, `rsx_command_processor.cpp`)**: Added `NV4097_SET_ALPHA_TEST_ENABLE`/`FUNC`/`REF`, `SET_COLOR_MASK`, `SET_FRONT/BACK_POLYGON_MODE`, `SET_CULL_FACE`, `SET_FRONT_FACE`, and `SET_CULL_FACE_ENABLE`, propagated into `RsxDrawCall`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase43_rsx_nv4097_expansion()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.43.0-wasm`.
- **Verification**: **702 ST / 709 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.42.0-wasm] — 2026-12-29
### Added
- **HLE NID Registry & Core Modules (`wasm/loader/prx_loader.{h,cpp}`, `wasm/wasm_exports.cpp`)**: Added `HleModuleRegistry::RegisterCoreModules()` and `FindSymbolName()` registering stateful `cellSysmodule` (`Initialize`, `LoadModule`, `UnloadModule`, `IsLoaded`), `cellSysutil` (`CheckCallback`, `GetSystemParamInt`), and `sysPrxForUser` (`sys_process_exit`, `sys_ppu_thread_get_id`, `sys_lwmutex_create`), auto-registered on WASM init.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase42_hle_core_modules()` verifying stateful module lifecycle and unresolved NID diagnostics.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.42.0-wasm`.
- **Verification**: **698 ST / 705 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.41.0-wasm] — 2026-12-29
### Added
- **PRX/ELF64 Relocation Expansion (`wasm/loader/prx_loader.cpp`)**: Added 6 PPC64 ELF relocation handlers: `R_PPC64_NONE` (`0`), `R_PPC64_ADDR16_HIGHER` (`39`), `R_PPC64_ADDR16_HIGHERA` (`40`), `R_PPC64_ADDR16_HIGHEST` (`41`), `R_PPC64_ADDR16_HIGHESTA` (`42`), and `R_PPC64_REL64` (`44`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase41_prx_reloc_expansion()` synthesizing an `ET_DYN` `EM_PPC64` ELF64 and verifying all new relocation patches.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.41.0-wasm`.
- **Verification**: **688 ST / 695 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.40.0-wasm] — 2026-12-29
### Added
- **LV2 Syscall Expansion (`wasm/lv2/lv2_bridge.cpp`)**: Added `SYS_PROCESS_IS_SPU_LOCK_LINE_RESERVATION_ADDRESS` (`14`), `SYS_PROCESS_GETPPID` (`18`), `SYS_TIME_GET_TIMEZONE` (`146`), `SYS_FS_RENAME` (`813`), `SYS_FS_TRUNCATE` (`831`), and `SYS_FS_FTRUNCATE` (`832`) with CellOS error codes (`CELL_EFAULT`, `CELL_ENOENT`, `CELL_EBADF`, `CELL_EINVAL`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase40_lv2_syscall_expansion()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.40.0-wasm`.
- **Verification**: **683 ST / 690 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.39.0-wasm] — 2026-12-29
### Added
- **PPU Thread & Sync Expansion (`wasm/lv2/lv2_bridge.{h,cpp}`)**: Added recursive mutex support (`SYS_SYNC_RECURSIVE` flag `0x10`, `recursion_count`), non-owner `CELL_EPERM` check on `SYS_MUTEX_UNLOCK`, `SYS_PPU_THREAD_GET_STACK_INFORMATION` (`49`), `SYS_PPU_THREAD_RENAME` (`56`), `SYS_COND_SIGNAL_TO` (`110`), and `SYS_SEMAPHORE_GET_VALUE` (`114`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase39_ppu_thread_sync_expansion()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.39.0-wasm`.
- **Verification**: **675 ST / 682 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.38.0-wasm] — 2026-12-29
### Added
- **SPU Double-Precision FP & FPSCR (`wasm/cpu/spu_interpreter.{h,cpp}`)**: Added 14 upstream-verified `op11` instructions: `DFA` (`0x2CC`), `DFS` (`0x2CD`), `DFM` (`0x2CE`), `DFMA` (`0x35C`), `DFMS` (`0x35D`), `DFNMS` (`0x35E`), `DFNMA` (`0x35F`), `DFCGT` (`0x2C3`), `DFCMGT` (`0x2CB`), `DFCEQ` (`0x3C3`), `DFCMEQ` (`0x3CB`), `DFTSV` (`0x3BF`), `FSCRRD` (`0x398`), `FSCRWR` (`0x3BA`) with 128-bit `V128 fpscr`. Automated audit against pinned `SPUOpcodes.h`: **136/140 `op11` implemented (97.1%), 0 mismatches**.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase38_spu_double_fp_fpscr()` verifying NaN/Inf/magnitude compares, `DFTSV` special-value masks, FMA sign variants, and `FSCRWR`/`FSCRRD`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.38.0-wasm`.
- **Verification**: **662 ST / 669 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.37.0-wasm] — 2026-12-29
### Added
- **SPU Channels & MFC Tag/Stall Semantics (`wasm/cpu/spu_interpreter.{h,cpp}`)**: Added `SPU_WrDec`/`SPU_RdDec` (ch 7/8), `SPU_RdEventMask` (ch 11), `MFC_RdTagMask` (ch 12), `SPU_RdMachStat` (ch 13), `MFC_WrTagUpdate` (ch 23), masked `MFC_RdTagStat` (ch 24), `MFC_RdListStallStat`/`MFC_WrListStallAck` (ch 25/26), and `SPU_WrOutIntrMbox` (ch 30) with accurate `RCHCNT` counts.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase37_spu_channels_mfc()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.37.0-wasm`.
- **Verification**: **648 ST / 655 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.36.0-wasm] — 2026-12-29
### Added
- **SPU `op11` Expansion (`wasm/cpu/spu_interpreter.cpp`)**: Added 12 upstream-verified `op11` instructions: `BIZ` (`0x128`), `BINZ` (`0x129`), `BIHZ` (`0x12A`), `BIHNZ` (`0x12B`), `BISL` (`0x1A9`), `ROTQMBYI` (`0x1FD`), `CGX` (`0x342`), `BGX` (`0x343`), `MPYS` (`0x3C7`), `FCMGT` (`0x2CA`), `FCMEQ` (`0x3CA`), `FI` (`0x3D4`). Automated audit against pinned `RPCS3/rpcs3@127867be` `SPUOpcodes.h`: **122/140 `op11` implemented, 0 mismatches**.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase36_spu_op11_expansion()` covering indirect conditional branches, `BISL` link save, `ROTQMBYI` zero-fill, `CGX`/`BGX` carry/borrow propagation, `MPYS`, and `FCMGT`/`FCMEQ` NaN/magnitude behavior.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.36.0-wasm`.
- **Verification**: **638 ST / 645 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.35.0-wasm] — 2026-12-29
### Added
- **PPU VMX FP Rounding & Convert Ops (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VRFIN` (`0x20A`), `VRFIZ` (`0x24A`), `VRFIP` (`0x28A`), `VRFIM` (`0x2CA`), `VCFUX` (`0x30A`), `VCFSX` (`0x34A`), `VCTUXS` (`0x38A`), `VCTSXS` (`0x3CA`) with NaN/Inf/saturation (`VSCR[SAT]`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase35_vmx_fp_round_convert()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.35.0-wasm`.
- **Verification**: **625 ST / 632 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.34.0-wasm] — 2026-12-29
### Added
- **PPU VMX Pack/Shift & Logic Verification (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VPKUHUM` (`0x00E`), `VPKUWUM` (`0x04E`), `VPKSHUS` (`0x10E`), `VPKSWUS` (`0x14E`), `VPKPX` (`0x30E`), `VSL` (`0x1C4`), `VSR` (`0x2C4`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase34_vmx_logic_sel_and_pack_shift()` verifying `VPKUHUM`/`VPKSHUS`, `VAND`/`VANDC`/`VOR`/`VXOR`/`VNOR`/`VSEL`, and `VSL`/`VSR` byte carries.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.34.0-wasm`.
- **Verification**: **609 ST / 616 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.33.0-wasm] — 2026-12-29
### Added
- **PPU VMX Pack/Unpack Ops (`wasm/cpu/ppu_interpreter.cpp`)**: Added 10 upstream-verified ops: `VPKUHUS` (`0x08E`), `VPKUWUS` (`0x0CE`), `VPKSHSS` (`0x18E`), `VPKSWSS` (`0x1CE`), `VUPKHSB` (`0x20E`), `VUPKHSH` (`0x24E`), `VUPKLSB` (`0x28E`), `VUPKLSH` (`0x2CE`), `VUPKHPX` (`0x34E`), `VUPKLPX` (`0x3CE`) with `VSCR[SAT]` updates. (Note: `VUPKHSW`/`VUPKLSW` are VSX/POWER7, not in Cell/PPU Altivec `PPUOpcodes.h`.)
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase33_vmx_pack_unpack()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.33.0-wasm`.
- **Verification**: **592 ST / 599 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.32.0-wasm] — 2026-12-29
### Added
- **PPU VMX FP Estimates (`wasm/cpu/ppu_interpreter.cpp`)**: Added `VREFP` (`0x10A`), `VRSQRTEFP` (`0x14A`), `VEXPTEFP` (`0x18A`), `VLOGEFP` (`0x1CA`) with Altivec NaN/Inf/signed-zero special-value semantics.
- **Second Multi-Syscall PPC64 ELF64 E2E (`tests/e2e/browser_cdp_e2e.mjs`)**: Added ELF2 (`SYS_PROCESS_GETPID` + `SYS_TTY_WRITE` `"ELF2 MULTISYS OK\n"` + `SYS_PROCESS_EXIT`) executed in real Chrome `159.0.8154.112` (**18/18 E2E passed**).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase32_vmx_fp_estimates()`.
- **Prebuilt Artifacts**: Rebuilt `web/wasm/rpcs3_wasm.{js,wasm}` at `0.32.0-wasm`.
- **Verification**: **575 ST / 582 PT C++**, **51 JS**, **18 Chrome CDP E2E** passing, 0 warnings.

## [0.31.0-wasm] — 2026-12-29
### Added & Audited
- **PPU VMX Unsigned/Signed Greater-Than Compare Ops (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Verified against pinned `RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b` `PPUOpcodes.h`:
  - Added `VCMPGTUB` (`0x206`), `VCMPGTUH` (`0x246`), `VCMPGTUW` (`0x286`), `VCMPGTSB` (`0x306`), `VCMPGTSH` (`0x346`), and `VCMPGTSW` (`0x386`).
- **Full Re-Audit Against Pinned Upstream**:
  - **SPU `op11`**: `102` handlers checked → **`0` mismatches**.
  - **PPU VMX**: `74` handlers checked → **`0` mismatches**.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase31_vmx_vcmpgt()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.31.0-wasm`.
- **Verification**: **565 ST / 572 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.30.0-wasm] — 2026-12-29
### Added
- **PPU VMX Permute/Shift/Rotate Ops (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Verified against pinned `RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b` `PPUOpcodes.h`:
  - Added `VPERM` (`vop_ma=0x2B`), `VSLDOI` (`vop_ma=0x2C`), `VRLB` (`0x004`), `VRLH` (`0x044`), `VRLW` (`0x084`), `VSRAB` (`0x304`), `VSRAH` (`0x344`), and `VSRAW` (`0x384`).
- **SPU High-High Halfword Multiply Ops (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified against upstream `SPUOpcodes.h` and added `MPYHHU` (`0x3CE`), `MPYHHA` (`0x346`), and `MPYHHAU` (`0x34E`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase30_vmx_perm_rot_sra_and_spu_mpy()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.30.0-wasm`.
- **Verification**: **557 ST / 564 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.29.0-wasm] — 2026-12-29
### Audited, Fixed & Added
- **Automated Upstream Opcode Audits (`RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`)**:
  - **SPU `op11` full audit**: 99 handlers checked against `rpcs3/Emu/Cell/SPUOpcodes.h` → **0 mismatches**.
  - **PPU VMX audit**: 50 handlers checked against `rpcs3/Emu/Cell/PPUOpcodes.h` → caught & fixed 2 mismatches:
    - `VCMPEQFP`: `0x006` → `0x0C6`
    - `VSRW`: `0x2C4` → `0x284`
- **PPU VMX Compare/Splat/Shift Ops (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Added `VCMPEQUB` (`0x006`), `VCMPEQUH` (`0x046`), `VCMPEQUW` (`0x086`), `VSLB` (`0x104`), `VSLH` (`0x144`), `VSRB` (`0x204`), `VSPLTB` (`0x20C`), `VSRH` (`0x244`), `VSPLTH` (`0x24C`), `VSPLTISB` (`0x30C`), `VSPLTISH` (`0x34C`), and `VSPLTISW` (`0x38C`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase29_vmx_cmp_splat_shift_and_fixes()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.29.0-wasm`.
- **Verification**: **539 ST / 546 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.28.0-wasm] — 2026-12-29
### Fixed & Added
- **Upstream-Verified SPU Opcode Fixes (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified against pinned `RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b` `SPUOpcodes.h`:
    - Fixed `ORC` encoding `0x249` → `0x2C9`
    - Fixed `EQV` encoding `0x248` → `0x249`
  - Added `CGTH` (`0x248`), `CLGTH` (`0x2C8`), `CEQH` (`0x3C8`), and `GB` (`0x1B0`).
- **PPU VMX Wrapping Arithmetic & Merge Ops (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Added `VADDUBM` (`0x000`), `VADDUHM` (`0x040`), `VSUBUBM` (`0x400`), `VSUBUHM` (`0x440`), `VSUBUWM` (`0x480`), `VMRGHB` (`0x00C`), `VMRGHH` (`0x04C`), `VMRGHW` (`0x08C`), `VMRGLB` (`0x10C`), `VMRGLH` (`0x14C`), and `VMRGLW` (`0x18C`).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase28_vmx_wrap_merge_and_spu_half_cmp()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.28.0-wasm`.
- **Verification**: **515 ST / 522 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.27.0-wasm] — 2026-12-29
### Added
- **27 Upstream-Verified PPU VMX & SPU RI10 Instructions**:
  - **PPU VMX (`wasm/cpu/ppu_interpreter.cpp`)**: `VMAXUB`/`VMAXUH`/`VMAXUW`/`VMAXSB`/`VMAXSH`/`VMAXSW`/`VMINUB`/`VMINUH`/`VMINUW`/`VMINSB`/`VMINSH`/`VMINSW` plus saturating `VSUBUBS`/`VSUBUHS`/`VSUBSBS`/`VSUBSHS` (setting `VSCR[SAT]`).
  - **SPU `op8` RI10 (`wasm/cpu/spu_interpreter.cpp`)**: `ORI`/`ORHI`/`ORBI`/`SFHI`/`ANDI`/`ANDHI`/`ANDBI`/`AHI`/`XORI`/`XORHI`/`XORBI`.
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase27_vmx_minmax_sub_and_spu_imm_logic()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.27.0-wasm`.
- **Verification**: **496 ST / 503 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.26.0-wasm] — 2026-12-29
### Fixed & Added
- **PPU VMX/Altivec `VSCR[SAT]` & Opcode Fix (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Verified against pinned upstream `RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b` `PPUOpcodes.h`: corrected `0x80` (`128`) label to `VADDUWM` (wrapping u32 add).
  - Implemented saturating VMX ops updating `VSCR[SAT]` (bit 0): `VADDUBS` (`0x200`), `VADDUHS` (`0x240`), `VADDUWS` (`0x280`), `VADDSBS` (`0x300`), `VADDSHS` (`0x340`), `VADDSWS` (`0x380`), `VSUBUWS` (`0x680`), `VSUBSWS` (`0x780`), plus `MFVSCR` (`0x604`) and `MTVSCR` (`0x644`).
- **SPU `op8` RI10 Immediate Compare & Halt Ops (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact encodings in upstream `SPUOpcodes.h` and added `CGTHI` (`0x4D`), `CGTBI` (`0x4E`), `HGTI` (`0x4F`), `CLGTHI` (`0x5D`), `CLGTBI` (`0x5E`), `HLGTI` (`0x5F`), `CEQHI` (`0x7D`), `CEQBI` (`0x7E`), and `HEQI` (`0x7F`).
- **Real Chrome 159 Direct Pipeline E2E (`tests/e2e/browser_cdp_e2e.mjs`)**:
  - Piped WASM `RsxCommandProcessor` clear color (`0x1D90`, `0xFF336699`) directly into a live WebGPU render pass and verified exact GPU pixel readback `[51,102,153,255]`.
  - Streamed real PCM pulled from WASM `AudioBridge` (`8192` frames) directly into a live `AudioWorkletNode` → `AnalyserNode` graph (`peak=0.250`, underrun/overrun counters monitored).
- **Tests (`tests/cpp/test_suite.cpp`)**: Added `test_phase26_vmx_vscr_and_spu_ri10()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.26.0-wasm`.
- **Verification**: **465 ST / 472 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.25.0-wasm] — 2026-12-29
### Added
- **Upstream-Verified SPU Halfword/Algebraic Rotate & Shift Ops (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact `op11` encodings directly against pinned `RPCS3/rpcs3@127867be7ace3eb40b2bdc0ac0b2e75bfedce18b` `rpcs3/Emu/Cell/SPUOpcodes.h`.
  - Added `ROTMA` (`0x05A`), `ROTMAI` (`0x07A`), `ROTH` (`0x05C`), `ROTHI` (`0x07C`), `ROTHM` (`0x05D`), `ROTHMI` (`0x07D`), `ROTMAH` (`0x05E`), `ROTMAHI` (`0x07E`), `SHLH` (`0x05F`), `SHLHI` (`0x07F`), and `STOPD` (`0x140`).
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase25_spu_rot_shift_halfword_and_stopd()`.
- **Prebuilt Artifacts**: Rebuilt and tracked `web/wasm/rpcs3_wasm.{js,wasm}` at `0.25.0-wasm`.
- **Verification**: **433 ST / 440 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.24.0-wasm] — 2026-12-29
### Added
- **Full-Stack Real Chrome WASM Homebrew Boot E2E (`tests/e2e/browser_cdp_e2e.mjs`)**:
  - Added section `3c` running the real compiled `web/wasm/rpcs3_wasm.{js,wasm}` module inside Google Chrome `159.0.8154.112` via `globalThis.createRpcs3Wasm()`.
  - Verifies explicit `-2` rejection of 64-byte synthetic encrypted `SCE\0` SELF/SPRX headers (no DRM bypass).
  - Builds and boots a legal minimal big-endian `EM_PPC64` ELF64 (`PT_LOAD` at `0x10000`) inside Chrome executing `SYS_TTY_WRITE(403)` (`"HELLO PS3-WASM\n"`) + `SYS_PROCESS_EXIT(3)` (`steps=9`, `r3=0`).
  - Verifies WASM `RSX` `NV4097_SET_COLOR_CLEAR_VALUE` (`0x1D90`, `0xFF336699`) round-trip and `AudioBridge` 440Hz PCM pull (`frames=8192`, `peak=0.250`).
- **Version Bump & Prebuilt Artifacts**: Bumped `wasm/wasm_exports.cpp`, `web/index.html`, and `tests/js/browser_runtime.test.mjs` to `0.24.0-wasm`; rebuilt tracked `web/wasm/rpcs3_wasm.{js,wasm}`.
- **Verification**: **412 ST / 419 PT C++**, **51 JS**, and **17 Chrome CDP E2E** assertions passing, 0 warnings.

## [0.23.0-wasm] — 2026-12-29
### Added
- **PPU Cache Management & MSR Ops (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Added `DCBZ` (`op31 xo=1014`, real 128-byte aligned cache-line zeroing with bounds-checked `MemoryFault`).
  - Added `DCBST` (`54`), `DCBF` (`86`), `DCBTST` (`246`), `DCBT` (`278`), `ICBI` (`982`), `MFMSR` (`83`), `MTMSR` (`146`), and `MTMSRD` (`178`).
- **Upstream-Verified SPU Sync/Hint/Rotate/Halt Ops (`wasm/cpu/spu_interpreter.cpp`)**:
  - Added `SYNC` (`0x002`), `DSYNC` (`0x003`), `HBR` (`0x1AC`), `ROTQMBI` (`0x1D9`), `HGT` (`0x258`), `HLGT` (`0x2D8`), and `HEQ` (`0x3D8`).
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase23_cache_msr_and_spu_sync_halt()` (**412 ST / 419 PT C++ assertions**, **51 JS assertions**, **12 Chrome CDP E2E assertions**).
- **Prebuilt Artifacts**: Rebuilt and updated tracked `web/wasm/rpcs3_wasm.{js,wasm}` to `0.23.0-wasm`.

## [0.22.0-wasm] — 2026-12-29 (`60c4489` / prebuilt `00736b5`)
### Added
- **Upstream-Verified SPU Control-Word Mask Generators (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact `op11` encodings and formulas in `rpcs3/Emu/Cell/SPUOpcodes.h` and `SPUInterpreter.cpp` and implemented `CBX` (`0x1D4`), `CHX` (`0x1D5`), `CWX` (`0x1D6`), `CDX` (`0x1D7`), `CBD` (`0x1F4`), `CHD` (`0x1F5`), `CWD` (`0x1F6`), and `CDD` (`0x1F7`).
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase22_spu_control_word_masks()` covering `ORX`, `XSWD`, `XSHW`, `XSBH`, `CBD`, `CHD`, `CWD`, `CDD`, and `CBX`.
  - Expanded to **391 ST / 398 PT C++ assertions**, **51 JS assertions**, and **12 Chrome CDP E2E assertions**.

## [0.21.0-wasm] — 2026-12-29 (`0cb878c`)
### Added
- **PRX `R_PPC64_REL24` / Import Stub Patching & Live Cross-Module Execution (`wasm/loader/prx_loader.{h,cpp}`)**:
  - Added `PrxPendingReloc` and `PrxModule::pending_relocs` tracking undefined-symbol `SHT_RELA` entries during load.
  - Added `R_PPC64_REL24` (`10`) and extended `ResolveImportsAcrossModules(handle, mem, mem_size)` to patch `R_PPC64_REL24` (preserving opcode & `AA`/`LK` bits with 24-bit signed range & 4-byte alignment checks), `R_PPC64_ADDR64`, `R_PPC64_ADDR32`, and `R_PPC64_REL32` directly into guest memory.
- **PPU `MTFSF` `FPSCR[RN]` Tracking (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Included `<cfenv>` and wired `std::fesetround()` from `state_.fpscr & 3u` inside `MTFSF` (`711`). *Note: WebAssembly hardware exposes only `FE_TONEAREST`, so rounding mode bits are faithfully tracked in `state_.fpscr`.*
- **SPU Sign-Extend & Or-Across (`wasm/cpu/spu_interpreter.cpp`)**:
  - Added `ORX` (`0x1F0`), `XSWD` (`0x2A6`), `XSHW` (`0x2AE`), and `XSBH` (`0x2B6`).
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase21_prx_rel24_stub_patching_and_fpscr_rn()` proving live cross-PRX PPC64 execution: `app.prx:module_start(100)` → patched `R_PPC64_REL24` `b` → `libmath.prx:add_42(100)` → returns **`142`**.
  - Expanded to **373 ST / 380 PT C++ assertions**, **51 JS assertions**, and **12 Chrome CDP E2E assertions**.

## [0.20.0-wasm] — 2026-12-29 (`7afa5ef`)
### Added
- **PRX Multi-Module Cross-Import Resolution (`wasm/loader/prx_loader.{h,cpp}`)**:
  - Added `resolved_imports` map to `PrxModule`.
  - Added `PrxLoader::ResolveExportGlobal(symbol_name, out_addr, out_handle, exclude_handle)` searching across all loaded PRX modules' export tables.
  - Added `PrxLoader::ResolveImportsAcrossModules(handle)` resolving unresolved symbols from peer loaded PRXs into `resolved_imports` while honestly preserving genuinely missing symbols in `unresolved_symbols`.
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase20_prx_cross_module_imports()` loading `libmath.prx` + `app.prx`, verifying cross-module export lookup, 1-of-2 import resolution to `0x1010`, and honest preservation of `missing_sym`.
  - Expanded to **365 ST / 372 PT C++ assertions**, **51 JS assertions**, and **12 Chrome CDP E2E assertions**.

## [0.19.0-wasm] — 2026-12-29 (`5f98380`)
### Fixed & Added
- **PPU Conditional Trap Instructions (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Fixed a real bug where `TW` (`op31 xo=4`) and `TWI` (`op=3`) trapped unconditionally regardless of `TO` bits.
  - Implemented exact PowerPC ISA 2.01 5-bit `TO` condition evaluation (signed LT/GT, EQ, unsigned LT/GT) for `TW`, `TWI` (32-bit), and added `TD` (`op31 xo=68`) and `TDI` (`op=2`) (64-bit).
- **PPU String Load/Store (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Added `LSWI` (`op31 xo=597`) and `STSWI` (`op31 xo=725`) with exact big-endian byte packing across consecutive GPRs and bounds-checked `MemoryFault` trapping.
- **`WebGpuRenderer` Real Browser E2E (`tests/e2e/browser_cdp_e2e.mjs`)**:
  - Added live integration test importing `/js/webgpu_renderer.js` inside Chrome `159.0.8154.112`, executing `init()` (`bcTextures=true`, `tsQuery=true`), `createVertexBuffer()`, and `renderDraws()` cleanly (**12 passed, 0 failed, 0 warnings**).
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase19_traps_and_string_ls()` (**359 ST / 366 PT C++ assertions**).

## [0.18.0-wasm] — 2026-12-29 (`e94952d`)
### Added
- **Real Google Chrome CDP E2E Verification (`tests/e2e/browser_cdp_e2e.mjs`)**:
  - Verified live in **Google Chrome `159.0.8154.112`** with bundled Vulkan SwiftShader ICD (`VK_ICD_FILENAMES`/`VK_DRIVER_FILES` → `/usr/lib/google-chrome/vk_swiftshader_icd.json`), zero external Playwright downloads required.
  - Verified `crossOriginIsolated === true`, `SharedArrayBuffer`, `OPFS`, `WASM 0.18.0-wasm`, and zero uncaught runtime exceptions.
  - Verified live **WebGPU Vulkan SwiftShader** gradient triangle rendering with `copyTextureToBuffer` + `mapAsync` RGBA pixel readback (`[88, 169, 176, 255]`).
  - Verified live **AudioWorklet 440Hz stereo PCM** output via `AnalyserNode` (`state=running`, `48000 Hz`, `peak=0.500`, `rms=0.355`).
  - Captured real browser screenshots: `docs/screenshots/e2e_browser.png` and `docs/screenshots/e2e_webgpu_canvas.png`.
  - **11 passed, 0 failed, 0 warnings**.
- **PPU `OE=1` Integer Overflow (`XER[OV|SO]`) (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Extended `SUBFC`/`SUBFCO` (`xo=8`), `ADDC`/`ADDCO` (`xo=10`), `SUBF`/`SUBFO` (`xo=40`), `NEG`/`NEGO` (`xo=104`), `MULLD`/`MULLDO` (`xo=233`), `MULLW`/`MULLWO` (`xo=235`), and `ADD`/`ADDO` (`xo=266`) with exact `XER[OV]` and sticky `XER[SO]` handling.
  - Added `test_phase18_ppu_oe_overflow()` (**351 ST / 358 PT C++ assertions**).
- **Fixed**: Updated stale `0.1.0-wasm` version labels in `web/index.html` (`<title>` and About dialog) to `0.18.0-wasm`.

## [0.17.0-wasm] — 2026-12-28 (`406fbd3`)
### Added
- **PPU Division Overflow (`OE=1`) & `XER[OV]`/`XER[SO]` (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Extended `DIVDU`/`DIVWU`/`DIVD`/`DIVW` (`xo | 512`) to handle `DIVDUO`/`DIVWUO`/`DIVDO`/`DIVWO`, setting `XER[OV]` and sticky `XER[SO]` on divide-by-zero or `INT_MIN / -1` overflow and clearing `XER[OV]` on non-overflowing divides.
- **Upstream-Verified SPU Quadword Bit/Byte Shift & Rotate Ops (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact `op11` encodings in `rpcs3/Emu/Cell/SPUOpcodes.h` and `SPUInterpreter.cpp` and implemented `ROTQBYBI` (`0x1CC`), `ROTQMBYBI` (`0x1CD`), `SHLQBYBI` (`0x1CF`), `ROTQBI` (`0x1D8`), `SHLQBI` (`0x1DB`), and `ROTQBII` (`0x1F8`).
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase17_div_overflow_and_spu_qshift()` verifying `DIVWO`/`DIVDO`/`DIVWUO` sticky `SO` semantics and all 6 new SPU quadword shifts/rotates.
  - Expanded to **343 ST / 350 PT C++ assertions** and **51 JS assertions**.

## [0.16.0-wasm] — 2026-12-28 (`8515e7f`)
### Added
- **PPU Multi-Word Load/Store (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Added `LMW` (`op=46`, load multiple word `rD..r31`) and `STMW` (`op=47`, store multiple word `rS..r31`) with exact `rA==0` base addressing semantics.
- **Upstream-Verified SPU Carry/Borrow Word Ops (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact `op11` encodings in `rpcs3/Emu/Cell/SPUOpcodes.h` and implemented `BG` (`0x042`), `CG` (`0x0C2`), `ADDX` (`0x340`), and `SFX` (`0x341`) across all four 32-bit lanes.
- **Tests (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase16_lmw_stmw_and_spu_carry()` covering multi-word round-trip and multi-lane carry/borrow propagation.
  - Expanded to **323 ST / 330 PT C++ assertions** and **51 JS assertions**.

## [0.15.0-wasm] — 2026-12-28 (`caa7a32`)
### Added
- **Upstream-Verified PPU Opcodes (`wasm/cpu/ppu_interpreter.cpp`)**:
  - Added `MULHDU` (`op31 xo=9`, unsigned 64×64→high 64 via `__uint128_t`), `POPCNTB` (`op31 xo=122`, per-byte population count), and `CMPB` (`op31 xo=508`, per-byte compare).
- **Upstream-Verified SPU Opcodes (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact `op11` encodings in `rpcs3/Emu/Cell/SPUOpcodes.h` and implemented `FSMH` (`0x1B5`), `FSMB` (`0x1B6`), `ROTQMBY` (`0x1DD`), `ROTQMBII` (`0x1F9`), and `SHLQBII` (`0x1FB`).
- **FPU Boundary & Special-Value Verification (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase15_opcode_parity_and_fpu_boundaries()` covering `MULHDU` max×max, `POPCNTB`, `CMPB`, PPU `FADD(+Inf + -Inf == NaN)` / `FABS(+Inf)` / `FNEG(-0.0 == +0.0)`, SPU `FSMH`/`FSMB`/`ROTQMBY`/`SHLQBII`/`ROTQMBII`, and SPU `FA(+Inf + -Inf == NaN)`.
  - Expanded to **320 ST / 327 PT C++ assertions** and **51 JS assertions**.

## [0.14.0-wasm] — 2026-12-28 (`4552ad4`)
### Added
- **PRX `module_start` / `module_stop` Real Guest PPU Execution (`wasm/loader/prx_loader.{h,cpp}`)**:
  - Added `ExecuteModuleEntry()` validating 4-byte alignment and module memory bounds, saving/restoring PPU `CIA`/`LR`/`r3`/`r4`/trap state, executing real PowerPC64 instructions up to `kReturnSentinel` (`0xFFFFFFF0`), and capturing return value or trap error.
  - Added `StartModule()` (executes `init_entry`, rolls back state to `Loaded` if guest traps or returns non-zero) and `StopModule()` (executes `fini_entry`, transitions `Initialized -> Finalized`).
- **Real SPU Atomic Reservation DMA (`wasm/cpu/spu_interpreter.{h,cpp}`)**:
  - Verified exact upstream constants in `rpcs3/Emu/Cell/MFC.h`: `MFC_GETLLAR_CMD` (`0xD0`), `MFC_PUTLLC_CMD` (`0xB4`), `MFC_PUTLLUC_CMD` (`0xB0`), status codes (`0`, `1`, `2`, `4`), and `MFC_RdAtomicStat` channel `27`.
  - Added thread-safe shared 128-byte cache-line reservation table guarded by `std::mutex`, real reservation invalidation on `PUTLLC`/`PUTLLUC`, failure preservation (never clobbering main memory on lost reservation), and unaligned/out-of-bounds `DmaFault` rejection.
- **5 Upstream-Verified SPU Opcodes (`wasm/cpu/spu_interpreter.cpp`)**:
  - Verified exact `op11` encodings in `rpcs3/Emu/Cell/SPUOpcodes.h`: `SFH` (`0x048`), `AH` (`0x0C8`), `FSM` (`0x1B4`), `SUMB` (`0x253`), and `MPYHH` (`0x3C6`).
- **Tests**: Added `test_phase14_prx_guest_exec_and_spu_atomics()` verifying real guest PRX `module_start`/`module_stop` memory writes & rollback, out-of-bounds entry rejection, 2-SPU `GETLLAR`/`PUTLLC` race loss & `PUTLLUC`, unaligned `GETLLAR` fault, and all 5 new SPU opcodes with boundary values. Expanded to **308 ST / 315 PT C++ assertions** and **51 JS assertions**.

## [0.13.0-wasm] — 2026-12-28 (`7ab746d`)
### Added
- **SPU Mailbox, Signal Channels & List DMA (`wasm/cpu/spu_interpreter.{h,cpp}`)**:
  - Verified exact upstream constants in `rpcs3/Emu/Cell/SPUThread.h` and `MFC.h`: `SPU_RdSigNotify1` (`3`), `SPU_RdSigNotify2` (`4`), `SPU_WrOutMbox` (`28`), `SPU_RdInMbox` (`29`), `MFC_PUTL_CMD`/`PUTLB`/`PUTLF` (`0x24–0x26`), `MFC_GETL_CMD`/`GETLB`/`GETLF` (`0x44–0x46`).
  - Added Cell BE inbound FIFO mailbox (depth 4), outbound mailbox (depth 1), signal notification channels 1 & 2, and PPU-side helpers (`PushInMbox`, `PopOutMbox`, `InMboxCount`, `OutMboxCount`, `WriteSignal1`, `WriteSignal2`), wired into `RCHCNT`, `RDCH`, and `WRCH`.
  - Implemented `ExecuteMfcListDma()` parsing big-endian 8-byte list entries `{ltsize, eal}`, advancing LSA aligned to 16 bytes, rejecting zero-size/out-of-bounds entries with `SpuStopReason::DmaFault`, and setting tag status only on real completion.
- **PRX Lifecycle & Export Address Resolution (`wasm/loader/prx_loader.{h,cpp}`)**:
  - Added `PrxModuleState` (`Unloaded` → `Loaded` → `Initialized` → `Finalized`), `export_addresses` (`load_base + st_value` bounds-checked against guest memory), `init_entry`/`fini_entry` tracking (`module_start`/`_start`, `module_stop`/`_fini`), `ResolveExport()`, `InitializeModule()`, and `FinalizeModule()`.
- **RSX WebGPU State Parity (`web/js/webgpu_renderer.js`)**:
  - Added 256-byte aligned `createUniformBuffer()` and `updateUniformBuffer()`.
  - Extended `getOrCreatePipeline()` cache key and descriptor with `topology`, `cullMode`, `frontFace`, `depthCompare`, `stencilTest`/`stencilCompare`/ops/masks, and `colorWriteMask`.
  - Updated `renderDraws()` to attach `depth24plus-stencil8` for stencil-only draws and call `pass.setStencilReference()`.
- **Full Runtime Integration Test (`tests/cpp/test_suite.cpp`)**:
  - Added `test_phase13_full_runtime_integration()` verifying PRX load/export/init → HLE NID call → SPU mailbox/signal/List DMA (`GETL`/`PUTL` + invalid entry fault) → SPU group start/join → RSX draw record → Audio 440Hz PCM → PRX finalize/unload → zero leaked workers.
  - Expanded to **284 ST / 291 PT C++ assertions** and **51 JS assertions**.

## [0.12.0-wasm] — 2026-12-28 (`3f9c458`)
### Added
- **SPU Thread Group Runtime Integration (`wasm/lv2/lv2_bridge.{h,cpp}`)**:
  - Added `Lv2SpuThread` owning an independent `SpuInterpreter` (256 KiB Local Store + 128 GPRs + MFC channel state) per thread, attached to shared PPU guest memory.
  - Implemented exact upstream syscalls verified in `rpcs3/Emu/Cell/lv2/lv2.cpp`: `SYS_SPU_THREAD_GET_EXIT_STATUS` (`165`), `SYS_SPU_THREAD_SET_ARGUMENT` (`166`), `SYS_SPU_THREAD_INITIALIZE` (`172`), `SYS_SPU_THREAD_WRITE_LS` (`181`), and `SYS_SPU_THREAD_READ_LS` (`182`).
  - Wired real `SpuInterpreter::Run()` execution into `SYS_SPU_THREAD_GROUP_START` (`173`) — concurrent `std::thread` workers under Emscripten Pthreads and cooperative fallback on single-thread — with blocking `spu_cv_` wait & lock-free join in `SYS_SPU_THREAD_GROUP_JOIN` (`178`) and safe teardown in `DESTROY` (`171`), `Reset()`, and `~Lv2Bridge()`.
  - Added `ActiveSpuWorkerCount()` and `GetSpuInterpreter()`.
- **Tests**: Added `test_phase12_spu_thread_groups_and_mfc()` verifying 2 concurrent SPU threads executing `AI`/`STQD`/`STOP` with distinct args & exit codes (`0x11`, `0x22`), `MFC_GET_CMD`/`MFC_PUT_CMD` DMA round-trip and out-of-bounds EA fault rejection, `write_ls`/`read_ls` bounds checks, and zero leaked workers. Expanded to **257 ST / 264 PT C++ assertions** and **51 JS assertions**.

## [0.11.0-wasm] — 2026-12-28 (`fc1ab78`)
### Added
- **PRX / HLE Browser WASM Exports (`wasm/wasm_exports.cpp`, `CMakeLists.txt`, `web/js/emulator_host.js`)**:
  - Wired `PrxLoader` and `HleModuleRegistry` into `EmulatorInstance` with clean reset in `rpcs3_wasm_reset()`.
  - Exported `rpcs3_wasm_load_prx`, `rpcs3_wasm_unload_prx`, `rpcs3_wasm_prx_get_loaded_count`, and `rpcs3_wasm_hle_get_unresolved_count`.
  - Added `loadPrx()`, `unloadPrx()`, `getPrxLoadedCount()`, and `getHleUnresolvedCount()` JS wrappers in `EmulatorHost`.
- **Tests**: Added JS→WASM checks verifying PRX/HLE exports, unknown handle unloading, and explicit `-2` rejection of encrypted `SPRX`/`SELF`. Expanded to **51 JS assertions** (233 ST / 240 PT C++ assertions).

## [0.10.0-wasm] — 2026-12-28 (`5efc63c`)
### Added
- **Unencrypted PRX / ELF64 Relocatable Loader & HLE Registry (`wasm/loader/prx_loader.{h,cpp}`)**:
  - Supports unencrypted big-endian PPC64 `ET_SCE_PPURELOCATABLEEXEC` (`0xFFA4`), `ET_DYN`, and `ET_REL` modules with `PT_LOAD` mapping, section/symtab/strtab parsing, and `SHT_RELA` relocations (`R_PPC64_RELATIVE`, `R_PPC64_ADDR64`, `R_PPC64_ADDR32`, `R_PPC64_REL32`, `R_PPC64_ADDR16_LO/HI/HA`).
  - Added `UnloadModule()` and explicit encrypted `SPRX`/`SELF` (`SCE\0`) rejection without DRM bypass.
  - Added NID-based `HleModuleRegistry` with unresolved-import logging (no fake NID stubs).
- **LV2 SPU Thread Group Syscalls (`wasm/lv2/lv2_bridge.{h,cpp}`)**:
  - Added `Lv2SpuThreadGroup`, `spu_mu_`, and exact upstream syscall handlers verified in `rpcs3/Emu/Cell/lv2/lv2.cpp`: `SYS_SPU_THREAD_GROUP_CREATE` (`170`), `DESTROY` (`171`), `START` (`173`), and `JOIN` (`178`).
- **WebGPU Device Loss Handling (`web/js/webgpu_renderer.js`)**:
  - Added `device.lost` promise handler to mark renderer unavailable, log a warning, and invoke `destroy()`.
- **Tests**: Added `test_phase10_prx_hle_and_spu_groups()` covering PRX loading, relocations, unloading, encrypted `SPRX`/`SELF` rejection, `HleModuleRegistry`, and LV2 SPU thread group lifecycle. Expanded to **233** (single-thread) / **240** (Pthreads) C++ WASM assertions and **47** JS assertions.

## [0.9.0-wasm] — 2026-12-28 (`deaaca7`)
### Added
- **Real Guest PPU Thread Execution (`sys_ppu_thread_start` `53` / `sys_ppu_thread_join` `44`)**:
  - Added `PpuInterpreter::AttachExternalMemory(ptr, size)` for zero-copy shared guest memory across guest threads (preserving the 2.3 GB budget).
  - Added `Lv2Bridge::GuestThreadRunner`, `SetGuestThreadRunner()`, `ActiveGuestThreadCount()`, dedicated 64 KiB stack allocation per guest thread, `std::thread` execution under Emscripten Pthreads (cooperative fallback in single-thread mode), blocking `threads_cv_` join, and clean teardown in `Reset()`/`~Lv2Bridge()`.
  - Wired `SetGuestThreadRunner` inside `wasm/wasm_exports.cpp` so WASM-side `sys_ppu_thread_start` runs independent `PpuInterpreter` instances.
- **WebGPU Pipeline Cache, Depth/Blend State & Texture Bind Groups (`web/js/webgpu_renderer.js`)**:
  - Added `getOrCreatePipeline(state)` caching `GPURenderPipeline` variants keyed by `depthTest`/`depthWrite`/`blendEnable`.
  - Added `createSampler()` and `createTextureBindGroup(texture, sampler)`.
  - Updated `renderDraws()` to attach `depthStencilAttachment` when needed, switch cached pipelines per draw, and bind `d.bindGroup`.
- **Tests**: Added `test_phase9_guest_ppu_threads_and_shared_mem()` verifying two real guest PowerPC64 threads computing, storing to shared memory, exiting via `sc 41`, joining with exact exit codes (`105`, `207`), and cleaning up workers. Expanded to **218** (single-thread) / **225** (Pthreads) C++ WASM assertions and **47** JS assertions.

## [0.8.0-wasm] — 2026-12-28 (`8d3990d`)
### Added
- **LV2 Fine-Grained Locking & Blocking Wait/Wakeup (`wasm/lv2/lv2_bridge.{h,cpp}`)**: Replaced the single coarse global mutex with fine-grained locks (`threads_mu_`, `sync_mu_`, `eq_mu_`, `mem_mu_`, `vfs_mu_`, `diag_mu_`), `std::condition_variable` wait/wakeup, `CELL_ETIMEDOUT` (`0x8001000B`) bounded timeouts, and per-thread `SetCurrentThreadId()`/`CurrentThreadId()`.
- **AudioWorklet Real PCM Test Tone & Stats**: Added `AudioBridge::PushTestTone()`, exported `rpcs3_wasm_push_test_tone`, `rpcs3_wasm_get_audio_available`, `rpcs3_wasm_get_audio_underruns`, `rpcs3_wasm_get_audio_overruns`, and added overrun/stats reporting in `web/js/audio_worklet_processor.js`.
- **Resume Guide**: Added `docs/NEXT_SESSION.md`.
- **Tests**: Expanded to **207** (single-thread) / **214** (Pthreads, incl. cross-thread event-port wakeup & 2-thread LV2 mutex contention) C++ WASM assertions and **47** JS assertions (incl. non-silent 440Hz PCM round-trip).

## [0.7.0-wasm] — 2026-12-28 (`ccd908b`)
### Added
- **PPU FPU Expansion (`wasm/cpu/ppu_interpreter.cpp`)**: Added `FRES` (op59 xo5=24), `FRE` (op63 xo5=24), `FRSQRTE` (op63 xo5=26), `FCTIW` (op63 xo=14), `FCTID` (op63 xo=814), `MFFS` (op63 xo=583), and `MTFSF` (op63 xo=711).
- **SPU Upstream Opcode Expansion (`wasm/cpu/spu_interpreter.cpp`)**: Verified exact opcodes from pinned `rpcs3/Emu/Cell/SPUOpcodes.h` and implemented `ABSDB` (`0x053`), `AVGB` (`0x0D3`), `GBH` (`0x1B1`), `GBB` (`0x1B2`), `CGTB` (`0x250`), `CNTB` (`0x2B4`), `CLGTB` (`0x2D0`), `FESD` (`0x3B8`), `FRDS` (`0x3B9`), and `CEQB` (`0x3D0`).
- **WebGPU Multi-Draw & Resource Tracking (`web/js/webgpu_renderer.js`)**: Added `createVertexBuffer()`, `createIndexBuffer()`, `createRgbaTexture()`, `ensureDepthTexture()` (`depth24plus-stencil8`), `renderDraws()`, `getEstimatedGpuBytes()`, and `destroy()`.
- **Concurrent Pthreads Execution Test**: Added real `std::thread` 2× `PpuInterpreter` concurrent execution test (`#ifdef __EMSCRIPTEN_PTHREADS__`) verifying 20,000 total instructions and exact GPR results with zero races.
- **LV2 Upstream Thread Syscalls & Deadlock Detection (`wasm/lv2/lv2_bridge.{h,cpp}`)**: Verified syscall IDs in `rpcs3/Emu/Cell/lv2/lv2.cpp` — corrected syscall `41` to `_sys_ppu_thread_exit`, added `sys_ppu_thread_get_join_state` (`46`), `sys_ppu_thread_set_priority` (`47`), `sys_ppu_thread_get_priority` (`48`), `sys_ppu_thread_start` (`53`), `CELL_EDEADLK` (`0x80010008`) on non-recursive mutex self-lock, and an internal `std::mutex` guarding `HandleSyscall` under Pthreads.
- **RSX Draw-List & Clear-Color WASM Bridge**: Exported `rpcs3_wasm_rsx_get_recorded_draw_count`, `rpcs3_wasm_rsx_get_recorded_draw`, `rpcs3_wasm_rsx_clear_recorded_draws`, `rpcs3_wasm_rsx_get_clear_color`, and `HEAPU32`; added `consumeRsxDraws()` / `getRsxClearColor()` in `web/js/emulator_host.js` and wired them into `web/js/app.js` `tick()`.
- **Tests**: Expanded to **200** (single-thread) / **201** (Pthreads) C++ WASM assertions and **43** JS assertions.

## [0.6.0-wasm] — 2026-12-28 (`29e2074`)
### Added
- **LV2 VFS Metadata & Seeking**: Verified exact syscall IDs from upstream `rpcs3/Emu/Cell/lv2/lv2.cpp` and implemented `sys_fs_stat` (`808`), `sys_fs_fstat` (`809`), `sys_fs_unlink` (`814`), and `sys_fs_lseek` (`818`, `SEEK_SET`/`SEEK_CUR`/`SEEK_END`) in `wasm/lv2/lv2_bridge.cpp`.
- **RSX & CPU Live Telemetry Exports**: Exported `rpcs3_wasm_rsx_submit_cmd`, `rpcs3_wasm_rsx_get_draws_issued`, `rpcs3_wasm_rsx_get_unhandled_count`, `rpcs3_wasm_ppu_get_executed`, and `rpcs3_wasm_spu_get_executed` in `wasm/wasm_exports.cpp` & `CMakeLists.txt`.
- **Tests**: Expanded to **167 C++ WASM assertions** (single-thread & Pthreads) and **38 JS assertions**.

## [0.5.0-wasm] — 2026-12-28 (`c53c96e`)
### Added
- **LV2 Event Ports & Queue Drain**: Added `Lv2EventPort`, `Lv2Bridge::PushEvent()`, `SYS_EVENT_QUEUE_DRAIN` (`133`), `SYS_EVENT_PORT_CONNECT_LOCAL` (`134`), `SYS_EVENT_PORT_CREATE` (`138`), `SYS_EVENT_PORT_DESTROY` (`139`), and `SYS_EVENT_PORT_SEND` (`140`).
- **RSX NV4097 Diagnostics**: Added `RsxCommandProcessor::UnhandledMethods()` to deduplicate and record unknown NV4097 methods instead of ignoring them silently, and explicitly recognized surface, depth/stencil, blend, clear rect, and shader state registers.
- **OPFS / IndexedDB Boot Hydration**: Added `StorageManager.readFile(name)` and hydrated persisted files automatically into `/dev_hdd0/<name>` via `host.mountVfsFile()` on boot in `web/js/app.js`.
- **Tests**: Expanded to **153 C++ WASM assertions** (single-thread & Pthreads) and **34 JS assertions**.

## [0.4.0-wasm] — 2026-12-28 (`2218c2a`)
### Added
- **LV2 Threads & Event Queues**: Added `Lv2Thread`, `Lv2Event`, `Lv2EventQueue`, `SYS_PPU_THREAD_CREATE`/`JOIN`/`DETACH`/`GET_ID` (41, 44, 45, 52), and `SYS_EVENT_QUEUE_CREATE`/`DESTROY`/`RECEIVE`/`TRYRECEIVE` (128–131) in `wasm/lv2/lv2_bridge.{h,cpp}`.
- **VFS Mounting Export**: Exported `rpcs3_wasm_mount_vfs_file` and `HEAPF32` in `wasm/wasm_exports.cpp` & `CMakeLists.txt`; added `mountVfsFile(vfsPath, uint8Bytes)` and `pullAudioFrames(frames)` in `web/js/emulator_host.js`; mounted uploaded files into `/dev_hdd0/<name>` in `web/js/app.js`.
- **WebGPU Live Pipeline & Audio Pump**: Added `initPipeline(vsWgsl, fsWgsl)` and `renderFrame(...)` to `web/js/webgpu_renderer.js`; enabled `AudioWorklet` + `setAudioSampleRate`, initialized the pipeline, and pumped audio frames & `renderFrame()` inside `app.js` `tick()`.
- **Tests**: Added `test_phase4_parity_and_lv2_threads()` in `tests/cpp/test_suite.cpp` and `_rpcs3_wasm_mount_vfs_file` check in `tests/js/browser_runtime.test.mjs`. Expanded to **138 C++ WASM assertions** (single-thread & Pthreads) and **33 JS assertions**.

## [0.3.0-wasm] — 2026-12-28 (`61b23f2`)
### Added
- **ELF64 Browser Hookup**: Exported `rpcs3_wasm_load_elf`, `rpcs3_wasm_get_last_error`, `rpcs3_wasm_get_tty`, `rpcs3_wasm_clear_tty`, `rpcs3_wasm_set_audio_sample_rate`, and `rpcs3_wasm_pull_audio` (`_malloc`/`_free`/`HEAPU8`). Wired `.elf`/`.self` loading directly into `web/js/app.js` with live TTY dock output and explicit SELF rejection diagnostics.
- **LV2 Kernel**: Added condition variables (`sys_cond_create`/`destroy`/`wait`/`signal`/`signal_all` 105–109) and in-memory VFS file syscalls (`sys_fs_open`/`read`/`write`/`close` 801–804).
- **RSX → WGSL Translator**: Added `DPH`, `DST`, `SSG`, `LIT`, and structural control flow (`IF`/`ELSE`/`ENDIF`) WGSL emission.
- **AudioWorklet Integration**: Added `enableWorklet()` and `pushSamples()` in `web/js/audio_manager.js`.
- **Tests**: Expanded to **119 C++ WASM assertions** (single-thread & Pthreads) and **32 JS assertions**.

## [0.2.0-wasm] — 2026-12-28 (`407fac3`)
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
