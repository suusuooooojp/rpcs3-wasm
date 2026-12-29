# PPU / SPU Opcode Parity Matrix

Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Updated at: `0.23.0-wasm` (base `00736b5`)

- **PPU**: `wasm/cpu/ppu_interpreter.cpp` (**1,550 LOC**) vs upstream `rpcs3/Emu/Cell/PPUInterpreter.cpp` (**7,915 LOC**)
- **SPU**: `wasm/cpu/spu_interpreter.cpp` (**1,065 LOC**) vs upstream `rpcs3/Emu/Cell/SPUInterpreter.cpp` (**3,363 LOC**)

Unimplemented opcodes explicitly halt with `PpuTrapReason::UnimplementedOpcode` / `SpuStopReason::UnimplementedOpcode` and are **never** silently replaced with NOPs.

## PPU (PowerPC 64-bit)

| Category | Implemented (WASM) | Upstream Reference (`PPUInterpreter.cpp`) | Unit Tested | Native Parity Verified | Boundary Values Tested | Notes / Remaining Gaps |
| --- | --- | --- | --- | --- | --- | --- |
| Integer ALU | `ADDI`/`ADDIS`/`ADD`/`ADDO`/`ADDC`/`ADDCO`/`ADDE`/`SUBF`/`SUBFO`/`SUBFC`/`SUBFCO`/`SUBFIC`/`NEG`/`NEGO`/`MULLI`/`MULLW`/`MULLWO`/`MULHW`/`MULHWU`/`MULHD`/`MULHDU`/`MULLD`/`MULLDO`/`DIVW`/`DIVWO`/`DIVWU`/`DIVWUO`/`DIVD`/`DIVDO`/`DIVDU`/`DIVDUO`, `AND`/`OR`/`XOR`/`NAND`/`NOR`/`EQV`/`ANDC`/`ORC`, `SLW`/`SRW`/`SRAW`/`SLD`/`SRD`/`SRAD`, `RLWINM`/`RLWIMI`/`RLWNM`/`RLDICL`/`RLDICR`/`RLDIC`/`RLDIMI`, `EXTSB`/`EXTSH`/`EXTSW`, `CNTLZW`/`CNTLZD`/`POPCNTB`/`CMPB`, `CMP`/`CMPL`/`CMPI`/`CMPLI` | Integer arithmetic, logical, rotate, compare handlers | Yes | No | Yes | `OE=1` `XER[OV|SO]` verified across `ADD`/`ADDC`/`SUBF`/`SUBFC`/`NEG`/`MULLW`/`MULLD`/`DIV*` (P17/P18). |
| Floating Point | `FADD`/`FSUB`/`FMUL`/`FDIV`/`FMADD`/`FMSUB`/`FNMADD`/`FNMSUB`/`FABS`/`FNABS`/`FNEG`/`FMR`/`FRSP`/`FCTIW`/`FCTIWZ`/`FCTID`/`FCTIDZ`/`FCFID`/`FCMPU`/`FCMPO`/`FRES`/`FRE`/`FRSQRTE`/`MFFS`/`MTFSF` | IEEE-754 scalar FPU handlers | Yes | No | Partial | `FPSCR[RN]` tracked + `std::fesetround()` called (P21); WASM hardware exposes only `FE_TONEAREST`. |
| Branch & CR | `B`/`BL`/`BA`/`BLA`/`BC`/`BCL`/`BCLR`/`BCCTR`, `CRAND`/`CRANDC`/`CROR`/`CRORC`/`CRXOR`/`CRNAND`/`CRNOR`/`CREQV`, `MCRF`/`MFCR`/`MTCRF` | Branch / CR handlers | Yes | No | Yes | Core PC-relative & link-register control flow verified. |
| Load / Store | `LBZ`/`LHZ`/`LHA`/`LWZ`/`LD`, `STB`/`STH`/`STW`/`STD`, `LMW`/`STMW`, `LSWI`/`STSWI`, indexed & update forms, byte-reverse (`LHBRX`/`LWBRX`/`STHBRX`/`STWBRX`), `LFS`/`LFD`/`STFS`/`STFD`, `LWARX`/`LDARX`/`STWCX.`/`STDCX.` | Memory access & atomic reservation handlers | Yes | No | Yes | `LMW`/`STMW` (P16) and `LSWI`/`STSWI` (P19) verified. |
| Vector (VMX / Altivec) | Core SIMD128 vector add/sub/mul/logical/permute/splat subset | VMX handlers | Yes | No | Partial | Full Altivec opcode matrix & VSCR saturation flag parity pending. |
| System / SPR / Cache | `MFSPR`/`MTSPR` (`LR`, `CTR`, `XER`, `TB`), `MFMSR`/`MTMSR`/`MTMSRD`, `DCBZ` (128B zero), `DCBST`/`DCBF`/`DCBTST`/`DCBT`/`ICBI`, `SC` (dispatched to `Lv2Bridge`), `SYNC`/`ISYNC`/`EIEIO` | System/SPR/cache handlers | Yes | No | Yes | `DCBZ` + `MSR` + cache hints added and verified in P23. |
| Exception / Trap | `TW`/`TD`/`TWI`/`TDI` (full 5-bit `TO` evaluation), explicit `UnimplementedOpcode`, `BudgetStop`, `Halted`, `Syscall` | Trap / exception handlers | Yes | No | Yes | Fixed unconditional `TW`/`TWI` bug and added `TD`/`TDI` in P19. |

## SPU (Cell Broadband Engine Synergistic Processing Unit)

| Category | Implemented (WASM) | Upstream Reference (`SPUInterpreter.cpp`) | Unit Tested | Native Parity Verified | Boundary Values Tested | Notes / Remaining Gaps |
| --- | --- | --- | --- | --- | --- | --- |
| Integer | `AI`/`SFI`/`A`/`SF`/`AH`/`SFH`/`CG`/`ADDX`/`BG`/`SFX`/`MPY`/`MPYI`/`MPYU`/`MPYH`/`MPYHH`/`SUMB`/`ABSDB`/`AVGB`/`CNTB`/`CLZ`/`ORX`/`XSWD`/`XSHW`/`XSBH`, `CEQ`/`CEQB`/`CEQI`/`CGT`/`CGTB`/`CGTI`/`CLGT`/`CLGTB`/`CLGTI`, `AND`/`ANDC`/`OR`/`ORC`/`XOR`/`EQV`/`NAND`/`NOR`, `IL`/`ILA`/`ILHU`/`IOHL` | SPU integer ALU handlers | Yes | No | Yes | `ORX`/`XSWD`/`XSHW`/`XSBH` (P21) & `CG`/`ADDX`/`BG`/`SFX` (P16) verified. |
| Floating Point | `FA`/`FS`/`FM`/`FMA`/`FNMS`/`FMS`/`FREST`/`FRSQEST`/`FCGT`/`FESD`/`FRDS` | SPU SIMD float handlers | Yes | No | Partial | NaN/`+Inf`/`-Inf` verified in P15; extended-range SPU rounding parity pending. |
| Vector / Shuffle | `SELB`/`SHUFB`, `CBX`/`CHX`/`CWX`/`CDX`/`CBD`/`CHD`/`CWD`/`CDD`, `GBB`/`GBH`/`FSM`/`FSMH`/`FSMB`, `SHLQBY`/`SHLQBYI`/`SHLQBYBI`/`SHLQBI`/`SHLQBII`/`ROTQBY`/`ROTQBYI`/`ROTQBYBI`/`ROTQBI`/`ROTQBII`/`ROTQMBY`/`ROTQMBYBI`/`ROTQMBI`/`ROTQMBII` | SPU quadword permute & shift handlers | Yes | No | Yes | `CB*`/`CH*`/`CW*`/`CD*` (P22) & `ROTQMBI` (P23) verified. |
| Branch / Hint | `BR`/`BRA`/`BRSL`/`BRASL`/`BI`/`BRZ`/`BRNZ`/`BRHZ`/`BRHNZ`/`BISL`/`IRET` (core), `HBR` | SPU branch handlers | Yes | No | Partial | `HBR` added in P23; `HBRA`/`HBRR` and interrupt-safe variants pending. |
| Load / Store | `LQD`/`STQD`/`LQX`/`STQX` (256 KiB LS masked & 16B aligned) | SPU Local Store handlers | Yes | No | Yes | Verified via `test_spu_interpreter()` & `test_phase12_spu_thread_groups_and_mfc()`. |
| Channel | `RDCH`/`WRCH`/`RCHCNT` (MFC staging `16–22`, `event_mask`, `SPU_RdSigNotify1`/`2` `3–4`, `MFC_RdAtomicStat` `27`, `SPU_WrOutMbox` `28`, `SPU_RdInMbox` `29`) | SPU channel handlers | Yes | No | Yes | Mailbox FIFO depth=4 (in) / 1 (out), signal delivery & atomic status read verified. |
| DMA / MFC | `MFC_GET`/`PUT`, List DMA `MFC_GETL`/`PUTL` (`0x44–0x46`/`0x24–0x26`), Atomic `MFC_GETLLAR` (`0xD0`), `MFC_PUTLLC` (`0xB4`), `MFC_PUTLLUC` (`0xB0`) | MFC DMA & reservation handlers | Yes | No | Yes | 128B thread-safe reservation contention verified in `test_phase14_prx_guest_exec_and_spu_atomics()`. |
| Control / Sync | `STOP`, `LNOP`, `NOP`, `SYNC`, `DSYNC`, `HGT`, `HLGT`, `HEQ` | SPU control handlers | Yes | No | Yes | `SYNC`/`DSYNC`/`HGT`/`HLGT`/`HEQ` verified in P23. |

## Browser E2E Status
- **Real Google Chrome `159.0.8154.112` CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`)**: **12 passed, 0 failed, 0 warnings**
  - `crossOriginIsolated === true`, `SharedArrayBuffer`, `OPFS`, `WASM 0.23.0-wasm`, zero runtime exceptions.
  - **WebGPU Vulkan SwiftShader** live gradient triangle rendered + `copyTextureToBuffer`/`mapAsync` pixel readback `[88, 169, 176, 255]`.
  - **`WebGpuRenderer.renderDraws()`** live execution (`gpuBytes=72`, `bcTextures=true`, `tsQuery=true`).
  - **AudioWorklet 440Hz stereo PCM** live output verified via `AnalyserNode` (`state=running`, `48000 Hz`, `peak=0.500`, `rms=0.355`).
  - Screenshots: `docs/screenshots/e2e_browser.png` and `docs/screenshots/e2e_webgpu_canvas.png`.
