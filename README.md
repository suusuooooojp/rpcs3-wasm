# rpcs3-wasm

Browser-native WebAssembly port of [RPCS3](https://github.com/RPCS3/rpcs3) featuring a dedicated **RSX → WebGPU** backend, **PPU/SPU Interpreters** with WebAssembly **SIMD128** and **Pthreads**, faithful RPCS3 desktop UI reproduction, and a strict **2.3 GB** memory budget.

- **Pinned Upstream RPCS3 Commit**: `127867be7ace3eb40b2bdc0ac0b2e75bfedce18b`
- **License**: GNU General Public License v2.0 (see [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md))

## Key Features
- **CPU**: PPU & SPU interpreters with direct-mapped decode caching, big-endian PS3 memory access, MFC DMA transfers, and WebAssembly SIMD128 acceleration.
- **GPU**: Dedicated `wasm/graphics/rsx_webgpu/` backend separated from the CPU core, including an instruction-level **RSX → WGSL** shader translator, pipeline cache, lazy texture manager (with BC/DXT fallback detection), aligned buffer pool, render target format resolver, sync manager, and query manager.
- **Memory Discipline**: Strict `2,300,000,000 bytes` budget enforced by `MemoryBudget` (64 MiB initial WASM heap, 80% warning, 90% LRU cache eviction, safe stop before hard limit) with a live **Memory Monitor** in the UI.
- **Faithful UI**: Preserves RPCS3's Qt Fusion dark layout, menu bar, toolbar, authentic upstream icons (`rpcs3/Icons/`), game list (list & grid views), log/TTY/WGSL docks, settings dialog, and DualShock 3 pads dialog.
- **Browser APIs**: WebGPU, Web Audio API (48 kHz SRC ring buffer), Gamepad API (+ keyboard fallback), OPFS / IndexedDB virtual storage, and WebAssembly Pthreads (COOP/COEP) with single-thread fallback.

## Project Structure
```text
rpcs3-wasm/
├── rpcs3/                 # Pinned upstream RPCS3 source tree (GPL-2.0)
├── wasm/                  # Emscripten C++20 WebAssembly core
│   ├── platform/          # MemoryBudget (2.3 GB) & runtime capability queries
│   ├── cpu/               # PPU / SPU interpreters (SIMD128 + decode cache)
│   ├── graphics/rsx_webgpu/ # Dedicated RSX WebGPU backend & WGSL translator
│   ├── audio/             # Web Audio ring buffer & SRC
│   ├── input/             # DualShock 3 input bridge
│   ├── lv2/               # LV2 syscall dispatch bridge
│   └── wasm_exports.cpp   # C ABI exported to JavaScript
├── web/                   # Faithful RPCS3 browser UI & JS managers
├── tests/                 # C++ WASM unit tests & JS runtime smoke tests
├── scripts/               # build_wasm.sh, run_tests.sh, serve.sh
├── docs/                  # ARCHITECTURE.md, COMPATIBILITY.md, MEMORY_BUDGET.md
└── .github/workflows/     # GitHub Actions CI (single-thread & Pthreads)
```

## Quick Start

### 1. Build WebAssembly (requires Emscripten SDK)
```bash
# Single-threaded + SIMD128 (universal fallback)
./scripts/build_wasm.sh OFF

# Multi-threaded Pthreads + SIMD128 (requires COOP/COEP headers)
./scripts/build_wasm.sh ON
```

### 2. Run Automated Tests
```bash
./scripts/run_tests.sh
```

### 3. Launch in Browser (with COOP/COEP for SharedArrayBuffer)
```bash
./scripts/serve.sh 8080
# Open http://localhost:8080 in a WebGPU-capable browser (Chrome/Edge 113+)
```

## Legal Notice
No copyrighted PlayStation 3 firmware, decryption keys, or game files are included or distributed. Users must provide only legally owned files.

## Status & Compatibility
See [`docs/COMPATIBILITY.md`](docs/COMPATIBILITY.md) for the exact, tested status of every subsystem and remaining milestones.
