# Test Results — `0.70.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **837 passed, 0 failed** | PPU `25.93 MIPS`, SPU `22.33 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **844 passed, 0 failed** | PPU `27.70 MIPS`, SPU `20.31 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `0.70.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| SPU `op11` upstream audit (`SPUOpcodes.h`) | **140/140 (100.0%), missing=0** | Fixed `op4` `MPYA`/`FMA`/`FMS` & added `op10` `CFLTS`/`CFLTU`/`CSFLT`/`CUFLT` + `HBRA`/`HBRR` in `0.61.0-wasm` |
