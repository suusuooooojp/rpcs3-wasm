#include "platform/platform_runtime.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#include <emscripten/threading.h>
#endif

#include <algorithm>
#include <thread>

namespace rpcs3_wasm {

uint64_t QueryWasmLinearMemoryBytes() {
#ifdef __EMSCRIPTEN__
    return static_cast<uint64_t>(emscripten_get_heap_size());
#else
    return 0ULL;
#endif
}

RuntimeCapabilities QueryRuntimeCapabilities() {
    RuntimeCapabilities caps;
#ifdef __wasm_simd128__
    caps.wasm_simd128 = true;
#else
    caps.wasm_simd128 = false;
#endif

#if defined(__EMSCRIPTEN_PTHREADS__)
    caps.wasm_pthreads = true;
    caps.cross_origin_isolated = true;
    caps.hardware_concurrency = emscripten_num_logical_cores();
    if (caps.hardware_concurrency == 0) caps.hardware_concurrency = 1;
#else
    caps.wasm_pthreads = false;
    caps.cross_origin_isolated = false;
    caps.hardware_concurrency = std::max(1u, std::thread::hardware_concurrency());
#endif

    caps.wasm_heap_bytes = QueryWasmLinearMemoryBytes();
    return caps;
}

} // namespace rpcs3_wasm
