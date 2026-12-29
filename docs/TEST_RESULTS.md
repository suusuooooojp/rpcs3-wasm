# Test Results — `0.75.0-wasm`

Updated: 2026-12-29

| Suite | Result | Notes |
| --- | --- | --- |
| Single-thread C++ (`build-wasm/rpcs3_wasm_tests.js`) | **859 passed, 0 failed** | PPU `25.57 MIPS`, SPU `25.75 MIPS`, decode cache hits `999998` |
| Pthreads C++ (`build-wasm-pthreads/rpcs3_wasm_tests.js`, 10 cores) | **866 passed, 0 failed** | PPU `27.92 MIPS`, SPU `19.04 MIPS`, decode cache hits `999998` |
| JavaScript Runtime (`tests/js/browser_runtime.test.mjs`) | **51 passed, 0 failed** | WASM `0.75.0-wasm` load, AudioBridge, Runtime checks |
| Real Chrome 159 CDP E2E (`tests/e2e/browser_cdp_e2e.mjs`) | **18 passed, 0 failed, 0 warnings** | `elf1`, `elf2`, `selfRc=-2`, `rsxGpuPixel=[51,102,153,255]`, `AudioBridge→AudioWorklet peak=0.250` |
| SPU `SPUOpcodes.h` upstream audit | **199/199 (100.0%), missing=0** | All tables `magn=0,1,2,3,4,7` complete as of `0.71.0-wasm` |
