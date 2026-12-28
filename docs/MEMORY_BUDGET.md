# Memory Budget Design (2.3 GB Ceiling)

## Hard Ceiling
- **Total Application-Managed Limit**: `2,300,000,000 bytes` (2.30 GB decimal)
- **Warning Threshold (80%)**: `1,840,000,000 bytes`
- **Eviction Threshold (90%)**: `2,070,000,000 bytes`
- **WASM Initial Linear Memory**: `64 MiB` (`67,108,864 bytes`)
- **WASM Maximum Linear Memory**: `2 GiB` (`2,147,483,648 bytes`)

## Tracked Categories
1. **WASM Linear Memory**: Reported directly via `emscripten_get_heap_size()`.
2. **JavaScript Memory**: Reported via `performance.memory.usedJSHeapSize` when exposed by the browser (shown as `N/A` on browsers that omit it).
3. **GPU Resource Budget**: Tracked across `RsxBufferManager` and `RsxTextureManager` (lazy upload, reuse pooling, LRU eviction).
4. **Emulator Cache**: Tracked across `PpuInterpreter` decode cache and `RsxPipelineCache`.

## Enforcement Policy
- **< 80%**: `NORMAL`
- **80% – 89.9%**: `WARNING` — UI turns amber and logs a warning.
- **90% – 99.9%**: `EVICTING` — `MemoryBudget` invokes registered eviction callbacks (`rsx_texture_cache`, `rsx_pipeline_cache`, `rsx_buffer_pool`, `ppu_decode_cache`) before accepting new allocations.
- **>= 100%**: `CRITICAL` — Allocation is rejected, `stop_requested_` is raised, and CPU interpreters halt safely rather than crashing the tab.

> Note: Browser engine internals and GPU driver allocations outside WebAssembly/WebGPU API accounting cannot be directly controlled from user-space JavaScript.
