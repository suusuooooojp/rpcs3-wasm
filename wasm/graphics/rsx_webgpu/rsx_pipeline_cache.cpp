#include "graphics/rsx_webgpu/rsx_pipeline_cache.h"
#include "platform/memory_budget.h"

#include <algorithm>
#include <vector>

namespace rpcs3_wasm::rsx {

PipelineKey PipelineKey::FromDrawCall(const RsxDrawCall& dc, uint32_t color_format_hash) {
    PipelineKey k;
    k.vp_hash = dc.vp_hash;
    k.fp_hash = dc.fp_hash;
    k.primitive = static_cast<uint32_t>(dc.primitive);
    k.color_format_hash = color_format_hash;
    k.depth_test = dc.depth_test;
    k.depth_write = dc.depth_write;
    k.stencil_test = dc.stencil_test;
    k.blend_enable = dc.blend_enable;
    k.cull_face_enable = dc.cull_face_enable;
    k.cull_face = dc.cull_face;
    k.front_face = dc.front_face;
    k.color_mask = dc.color_mask;
    k.alpha_test_enable = dc.alpha_test_enable;
    k.depth_func = dc.depth_func;
    k.blend_sfactor = dc.blend_sfactor;
    k.blend_dfactor = dc.blend_dfactor;
    k.blend_equation = dc.blend_equation;
    k.texture0_format = dc.texture0_format;
    k.poly_offset_fill_enable = dc.poly_offset_fill_enable;
    k.logic_op_enable = dc.logic_op_enable;
    k.stencil_func = dc.stencil_func;
    k.stencil_mask = dc.stencil_mask;
    k.stencil_func_mask = dc.stencil_func_mask;
    k.stencil_op_fail = dc.stencil_op_fail;
    k.stencil_op_zfail = dc.stencil_op_zfail;
    k.stencil_op_zpass = dc.stencil_op_zpass;
    k.depth_bounds_test = dc.depth_bounds_test;
    k.two_sided_stencil = dc.two_sided_stencil;
    k.back_stencil_func = dc.back_stencil_func;
    k.back_stencil_mask = dc.back_stencil_mask;
    k.line_width = dc.line_width;
    k.point_size = dc.point_size;
    k.blend_color = dc.blend_color;
    k.shade_mode = dc.shade_mode;
    k.fog_mode = dc.fog_mode;
    k.vertex0_format = dc.vertex0_format;
    return k;
}

uint64_t PipelineKey::ComputeHash() const {
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(vp_hash);
    mix(fp_hash);
    mix(primitive);
    mix(color_format_hash);
    mix(depth_test ? 1ULL : 0ULL);
    mix(depth_write ? 1ULL : 0ULL);
    mix(stencil_test ? 1ULL : 0ULL);
    mix(blend_enable ? 1ULL : 0ULL);
    mix(cull_face_enable ? 1ULL : 0ULL);
    mix(cull_face);
    mix(front_face);
    mix(color_mask);
    mix(alpha_test_enable ? 1ULL : 0ULL);
    mix(depth_func);
    mix(blend_sfactor);
    mix(blend_dfactor);
    mix(blend_equation);
    mix(texture0_format);
    mix(poly_offset_fill_enable ? 1ULL : 0ULL);
    mix(logic_op_enable ? 1ULL : 0ULL);
    mix(stencil_func);
    mix(stencil_mask);
    mix(stencil_func_mask);
    mix(stencil_op_fail);
    mix(stencil_op_zfail);
    mix(stencil_op_zpass);
    mix(depth_bounds_test ? 1ULL : 0ULL);
    mix(two_sided_stencil ? 1ULL : 0ULL);
    mix(back_stencil_func);
    mix(back_stencil_mask);
    mix(line_width);
    mix(point_size);
    mix(blend_color);
    mix(shade_mode);
    mix(fog_mode);
    mix(vertex0_format);
    return h;
}

RsxPipelineCache::RsxPipelineCache() {
    MemoryBudget::Instance().RegisterEvictionCallback(
        "rsx_pipeline_cache",
        [this](uint64_t needed) -> uint64_t {
            return this->EvictLRU(needed);
        });
}

RsxPipelineCache::~RsxPipelineCache() {
    MemoryBudget::Instance().UnregisterEvictionCallback("rsx_pipeline_cache");
    Clear();
}

const PipelineCacheEntry* RsxPipelineCache::Lookup(uint64_t key_hash, uint64_t frame) {
    auto it = cache_.find(key_hash);
    if (it == cache_.end()) {
        misses_++;
        return nullptr;
    }
    hits_++;
    it->second.last_used_frame = frame;
    return &it->second;
}

bool RsxPipelineCache::Insert(const PipelineCacheEntry& entry) {
    auto existing = cache_.find(entry.key_hash);
    if (existing == cache_.end() && cache_.size() >= kMaxEntries) {
        EvictLRU(entry.byte_size > 0 ? entry.byte_size : 1024);
        existing = cache_.find(entry.key_hash);
    }
    const uint64_t b = entry.vertex_wgsl.size() + entry.fragment_wgsl.size() + sizeof(PipelineCacheEntry);
    if (!MemoryBudget::Instance().TryReserve(MemoryCategory::EmulatorCache, b)) {
        return false;
    }
    if (existing != cache_.end()) {
        MemoryBudget::Instance().Release(MemoryCategory::EmulatorCache, existing->second.byte_size);
        cache_bytes_ -= existing->second.byte_size;
    }
    PipelineCacheEntry copy = entry;
    copy.byte_size = b;
    cache_[entry.key_hash] = std::move(copy);
    cache_bytes_ += b;
    return true;
}

uint64_t RsxPipelineCache::EvictLRU(uint64_t bytes_needed) {
    std::vector<std::pair<uint64_t, uint64_t>> order;
    for (const auto& [k, v] : cache_) {
        order.push_back({v.last_used_frame, k});
    }
    std::sort(order.begin(), order.end());

    uint64_t freed = 0;
    for (const auto& [_, key] : order) {
        if (freed >= bytes_needed) break;
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            const uint64_t b = it->second.byte_size;
            freed += b;
            cache_bytes_ = (cache_bytes_ >= b) ? (cache_bytes_ - b) : 0;
            MemoryBudget::Instance().Release(MemoryCategory::EmulatorCache, b);
            cache_.erase(it);
        }
    }
    return freed;
}

void RsxPipelineCache::Clear() {
    if (cache_bytes_ > 0) {
        MemoryBudget::Instance().Release(MemoryCategory::EmulatorCache, cache_bytes_);
    }
    cache_bytes_ = 0;
    cache_.clear();
}

} // namespace rpcs3_wasm::rsx
