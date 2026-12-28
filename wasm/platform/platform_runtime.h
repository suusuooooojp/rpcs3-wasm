#pragma once

#include <cstdint>
#include <cstring>

namespace rpcs3_wasm {

// Big-endian byte-swap helpers matching PS3 Cell Broadband Engine (PowerPC/SPU) semantics.
inline uint16_t bswap16(uint16_t v) {
    return __builtin_bswap16(v);
}

inline uint32_t bswap32(uint32_t v) {
    return __builtin_bswap32(v);
}

inline uint64_t bswap64(uint64_t v) {
    return __builtin_bswap64(v);
}

inline uint16_t read_be16(const uint8_t* ptr) {
    uint16_t v = 0;
    std::memcpy(&v, ptr, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return bswap16(v);
#else
    return v;
#endif
}

inline uint32_t read_be32(const uint8_t* ptr) {
    uint32_t v = 0;
    std::memcpy(&v, ptr, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return bswap32(v);
#else
    return v;
#endif
}

inline uint64_t read_be64(const uint8_t* ptr) {
    uint64_t v = 0;
    std::memcpy(&v, ptr, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return bswap64(v);
#else
    return v;
#endif
}

inline float read_be_f32(const uint8_t* ptr) {
    uint32_t bits = read_be32(ptr);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

inline double read_be_f64(const uint8_t* ptr) {
    uint64_t bits = read_be64(ptr);
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof(d));
    return d;
}

inline void write_be16(uint8_t* ptr, uint16_t v) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = bswap16(v);
#endif
    std::memcpy(ptr, &v, sizeof(v));
}

inline void write_be32(uint8_t* ptr, uint32_t v) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = bswap32(v);
#endif
    std::memcpy(ptr, &v, sizeof(v));
}

inline void write_be64(uint8_t* ptr, uint64_t v) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    v = bswap64(v);
#endif
    std::memcpy(ptr, &v, sizeof(v));
}

inline void write_be_f32(uint8_t* ptr, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    write_be32(ptr, bits);
}

inline void write_be_f64(uint8_t* ptr, double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof(bits));
    write_be64(ptr, bits);
}

struct RuntimeCapabilities {
    bool wasm_simd128 = false;
    bool wasm_pthreads = false;
    bool cross_origin_isolated = false;
    uint32_t hardware_concurrency = 1;
    uint64_t wasm_heap_bytes = 0;
};

RuntimeCapabilities QueryRuntimeCapabilities();
uint64_t QueryWasmLinearMemoryBytes();

} // namespace rpcs3_wasm
