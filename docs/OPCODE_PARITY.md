# PPU / SPU Opcode Parity Matrix

Pinned upstream RPCS3 commit: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`  
Generated at: `0.12.0-wasm` (`3f9c458`)

- **PPU**: `wasm/cpu/ppu_interpreter.cpp` (**1,306 LOC**) vs upstream `rpcs3/Emu/Cell/PPUInterpreter.cpp` (**7,915 LOC**)
- **SPU**: `wasm/cpu/spu_interpreter.cpp` (**597 LOC**) vs upstream `rpcs3/Emu/Cell/SPUInterpreter.cpp` (**3,363 LOC**)

Unimplemented opcodes explicitly halt with `PpuTrapReason::UnimplementedOpcode` / `SpuStopReason::UnimplementedOpcode` and are **never** silently replaced with NOPs.

## PPU (PowerPC 64-bit)

| Category | Implemented (WASM) | Upstream Reference (`PPUInterpreter.cpp`) | Unit Tested | Native Parity Verified | Boundary Values Tested | Notes / Remaining Gaps |
| --- | --- | --- | --- | --- | --- | --- |
| Integer ALU | `ADDI`/`ADDIS`/`ADD`/`ADDC`/`ADDE`/`SUBF`/`SUBFIC`/`MULLI`/`MULLW`/`MULHW`/`MULHD`/`DIVW`/`DIVD`, `AND`/`OR`/`XOR`/`NAND`/`NOR`/`EQV`/`ANDC`/`ORC`, `SLW`/`SRW`/`SRAW`/`SLD`/`SRD`/`SRAD`, `RLWINM`/`RLWIMI`/`RLWNM`/`RLDICL`/`RLDICR`/`RLDIC`/`RLDIMI`, `EXTSB`/`EXTSH`/`EXTSW`, `CNTLZW`/`CNTLZD`, `CMP`/`CMPL`/`CMPI`/`CMPLI` | Integer arithmetic, logical, rotate, compare handlers | Yes | No | Partial | `DIVWO`/`DIVDO`, overflow `OE=1` XER summary bits, `CMPB`, `POPCNTB` pending. |
| Floating Point | `FADD`/`FSUB`/`FMUL`/`FDIV`/`FMADD`/`FMSUB`/`FNMADD`/`FNMSUB`/`FABS`/`FNABS`/`FNEG`/`FMR`/`FRSP`/`FCTIW`/`FCTIWZ`/`FCTID`/`FCTIDZ`/`FCFID`/`FCMPU`/`FCMPO`/`FRES`/`FRE`/`FRSQRTE`/`MFFS`/`MTFSF` | IEEE-754 scalar FPU handlers | Yes | No | Partial | `NaN`/`Inf`/denormal/rounding-mode (`FPSCR[RN]`) edge cases pending native vector comparison. |
| Branch & CR | `B`/`BL`/`BA`/`BLA`/`BC`/`BCL`/`BCLR`/`BCCTR`, `CRAND`/`CRANDC`/`CROR`/`CRORC`/`CRXOR`/`CRNAND`/`CRNOR`/`CREQV`, `MCRF`/`MFCR`/`MTCRF` | Branch / CR handlers | Yes | No | Yes | Core PC-relative & link-register control flow verified. |
| Load / Store | `LBZ`/`LHZ`/`LHA`/`LWZ`/`LD`, `STB`/`STH`/`STW`/`STD`, indexed & update forms, byte-reverse (`LHBRX`/`LWBRX`/`STHBRX`/`STWBRX`), `LFS`/`LFD`/`STFS`/`STFD`, `LWARX`/`LDARX`/`STWCX.`/`STDCX.` | Memory access & atomic reservation handlers | Yes | No | Partial | `LMW`/`STMW`, `LSWI`/`STSWI`, unaligned cross-page edge cases pending. |
| Vector (VMX / Altivec) | Core SIMD128 vector add/sub/mul/logical/permute/splat subset | VMX handlers | Yes | No | Partial | Full Altivec opcode matrix & VSCR saturation flag parity pending. |
| System / SPR | `MFSPR`/`MTSPR` (`LR`, `CTR`, `XER`, `TB`), `SC` (dispatched to `Lv2Bridge`), `SYNC`/`ISYNC`/`EIEIO` | System/SPR handlers | Yes | No | Partial | `MFMSR`/`MTMSR`, `DCBT`/`ICBI` cache hints partially handled. |
| Exception / Trap | Explicit `UnimplementedOpcode`, `BudgetStop`, `Halted`, `Syscall` | Trap / exception handlers | Yes | No | Yes | `TW`/`TD`/`TWI`/`TDI` full trap conditions pending. |

## SPU (Cell Broadband Engine Synergistic Processing Unit)

| Category | Implemented (WASM) | Upstream Reference (`SPUInterpreter.cpp`) | Unit Tested | Native Parity Verified | Boundary Values Tested | Notes / Remaining Gaps |
| --- | --- | --- | --- | --- | --- | --- |
| Integer | `AI`/`SFI`/`A`/`SF`/`MPY`/`MPYI`/`MPYU`/`MPYH`/`ABSDB`/`AVGB`/`CNTB`/`CLZ`, `CEQ`/`CEQB`/`CEQI`/`CGT`/`CGTB`/`CGTI`/`CLGT`/`CLGTB`/`CLGTI`, `AND`/`ANDC`/`OR`/`ORC`/`XOR`/`EQV`/`NAND`/`NOR`, `IL`/`ILA`/`ILHU`/`IOHL` | SPU integer ALU handlers | Yes | No | Partial | `SFH`/`AH`/`MPYHH`/`SUMB`/`FSMB`/`FSMH`/`FSM` pending. |
| Floating Point | `FA`/`FS`/`FM`/`FMA`/`FNMS`/`FMS`/`FREST`/`FRSQEST`/`FCGT`/`FESD`/`FRDS` | SPU SIMD float handlers | Yes | No | Partial | Extended-range SPU rounding (no denormals / truncate-toward-zero) parity pending. |
| Vector / Shuffle | `SELB`/`SHUFB`, `GBB`/`GBH`, `SHLQBY`/`SHLQBYI`/`ROTQBY`/`ROTQBYI` | SPU quadword permute & shift handlers | Yes | No | Partial | `ROTQMBY`/`ROTQMBII`/`ROTQBII`/`SHLQBII` bit-level shifts pending. |
| Branch | `BR`/`BRA`/`BRSL`/`BRASL`/`BI`/`BRZ`/`BRNZ`/`BRHZ`/`BRHNZ`/`BISL`/`IRET` (core) | SPU branch handlers | Yes | No | Partial | Hint-for-branch (`HBR*`) and interrupt-safe variants pending. |
| Load / Store | `LQD`/`STQD`/`LQX`/`STQX` (256 KiB LS masked & 16B aligned) | SPU Local Store handlers | Yes | No | Yes | Verified via `test_spu_interpreter()` & `test_phase12_spu_thread_groups_and_mfc()`. |
| Channel | `RDCH`/`WRCH`/`RCHCNT` (MFC staging `16–22`, `event_mask`, `SPU_RdSigNotify1`/`2` `3–4`, `SPU_WrOutMbox` `28`, `SPU_RdInMbox` `29`) | SPU channel handlers | Yes | No | Yes | Mailbox FIFO depth=4 (in) / 1 (out), full/empty checks & signal delivery verified in `test_phase13_full_runtime_integration()`. |
| DMA / MFC | `MFC_GET_CMD` (`0x40`), `MFC_PUT_CMD` (`0x20`), `MFC_GETL_CMD` (`0x44–0x46`), `MFC_PUTL_CMD` (`0x24–0x26`) w/ strict EA/LS bounds checks | MFC DMA handlers | Yes | No | Yes | Barrier/fence ordering semantics and atomic `GETLLAR`/`PUTLLC` pending. |
| Control | `STOP` (records `stop_code` as thread exit status) | SPU control handlers | Yes | No | Yes | Verified across 2 concurrent SPU threads (`0x11`, `0x22`). |

## Browser E2E Status
- **Playwright**: Not installed in the sandbox environment (`which: no playwright`, `which: no chromium`; only `/usr/bin/npx` and `/usr/bin/google-chrome` are present).
- Live WebGPU Canvas screenshots and AudioWorklet speaker output remain **unverified** in-sandbox; Node.js tests are **never** reported as browser E2E verification.
