# Test Results — `0.60.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **784 passed, 0 failed** | PPU `26.05 MIPS`, SPU `23.24 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **791 passed, 0 failed** | PPU `27.24 MIPS`, SPU `21.76 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `0.60.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| SPU `op11` upstream audit (`SPUOpcodes.h`) | **140/140 (100.0%), missing=0** | Completed `MFSPR`, `MTSPR`, `IRET`, `BISLED` in `0.51.0-wasm` |
