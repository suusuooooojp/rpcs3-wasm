#pragma once

#include "graphics/rsx_webgpu/rsx_types.h"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace rpcs3_wasm::rsx {

struct PipelineKey {
    uint32_t vp_hash = 0;
    uint32_t fp_hash = 0;
    uint32_t primitive = 0;
    uint32_t color_format_hash = 0;
    bool depth_test = false;
    bool depth_write = true;
    bool stencil_test = false;
    bool blend_enable = false;
    bool cull_face_enable = false;
    uint32_t cull_face = 0x0405u;
    uint32_t front_face = 0x0901u;
    uint32_t color_mask = 0x01010101u;
    bool alpha_test_enable = false;
    uint32_t depth_func = 0x0201u;
    uint32_t blend_sfactor = 0x0001u;
    uint32_t blend_dfactor = 0x0000u;
    uint32_t blend_equation = 0x8006u;
    uint32_t texture0_format = 0;
    bool poly_offset_fill_enable = false;
    bool logic_op_enable = false;
    uint32_t stencil_func = 0x0207u;
    uint32_t stencil_mask = 0xFFu;
    uint32_t stencil_func_mask = 0xFFu;
    uint32_t stencil_op_fail = 0x1E00u;
    uint32_t stencil_op_zfail = 0x1E00u;
    uint32_t stencil_op_zpass = 0x1E00u;
    bool depth_bounds_test = false;
    bool two_sided_stencil = false;
    uint32_t back_stencil_func = 0x0207u;
    uint32_t back_stencil_mask = 0xFFu;
    uint32_t line_width = 0x08u;
    uint32_t point_size = 0x3F800000u;
    uint32_t blend_color = 0u;
    uint32_t shade_mode = 0x1D01u;
    uint32_t fog_mode = 0;
    uint32_t vertex0_format = 0;

    static PipelineKey FromDrawCall(const RsxDrawCall& dc, uint32_t color_format_hash = 0);
    uint64_t ComputeHash() const;
};

struct PipelineCacheEntry {
    uint64_t key_hash = 0;
    std::string vertex_wgsl;
    std::string fragment_wgsl;
    uint64_t byte_size = 0;
    uint64_t last_used_frame = 0;
};

class RsxPipelineCache {
public:
    static constexpr size_t kMaxEntries = 512;

    RsxPipelineCache();
    ~RsxPipelineCache();

    const PipelineCacheEntry* Lookup(uint64_t key_hash, uint64_t frame);
    bool Insert(const PipelineCacheEntry& entry);
    uint64_t EvictLRU(uint64_t bytes_needed);
    void Clear();

    size_t Size() const { return cache_.size(); }
    uint64_t CacheBytes() const { return cache_bytes_; }
    uint64_t Hits() const { return hits_; }
    uint64_t Misses() const { return misses_; }

private:
    std::unordered_map<uint64_t, PipelineCacheEntry> cache_;
    uint64_t cache_bytes_ = 0;
    uint64_t hits_ = 0;
    uint64_t misses_ = 0;
};

} // namespace rpcs3_wasm::rsx
