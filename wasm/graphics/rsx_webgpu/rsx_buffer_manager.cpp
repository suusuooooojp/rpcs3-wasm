#include "graphics/rsx_webgpu/rsx_buffer_manager.h"
#include "platform/memory_budget.h"

#include <algorithm>

namespace rpcs3_wasm::rsx {

RsxBufferManager::RsxBufferManager() {
    MemoryBudget::Instance().RegisterEvictionCallback(
        "rsx_buffer_pool",
        [this](uint64_t needed) -> uint64_t {
            return this->EvictUnused(needed, UINT64_MAX);
        });
}

RsxBufferManager::~RsxBufferManager() {
    MemoryBudget::Instance().UnregisterEvictionCallback("rsx_buffer_pool");
    Clear();
}

uint64_t RsxBufferManager::AlignSize(RsxBufferUsage usage, uint64_t raw_size) {
    if (raw_size == 0) return 0;
    const uint64_t align = (usage == RsxBufferUsage::Uniform) ? 256ULL : 4ULL;
    return ((raw_size + align - 1ULL) / align) * align;
}

uint64_t RsxBufferManager::AcquireBuffer(RsxBufferUsage usage, uint64_t raw_size, uint64_t current_frame) {
    const uint64_t aligned = AlignSize(usage, raw_size);
    if (aligned == 0) return 0;

    // Reuse an idle buffer of matching usage that is large enough (<= 2x bloat).
    for (auto& entry : pool_) {
        if (!entry.in_use && entry.usage == usage &&
            entry.aligned_size_bytes >= aligned &&
            entry.aligned_size_bytes <= aligned * 2ULL) {
            entry.in_use = true;
            entry.size_bytes = raw_size;
            entry.last_used_frame = current_frame;
            return entry.id;
        }
    }

    if (!MemoryBudget::Instance().TryReserve(MemoryCategory::GpuResource, aligned)) {
        return 0;
    }

    RsxBufferEntry entry;
    entry.id = next_id_++;
    entry.usage = usage;
    entry.size_bytes = raw_size;
    entry.aligned_size_bytes = aligned;
    entry.last_used_frame = current_frame;
    entry.in_use = true;
    total_bytes_ += aligned;
    pool_.push_back(entry);
    return entry.id;
}

void RsxBufferManager::ReleaseBuffer(uint64_t id) {
    for (auto& entry : pool_) {
        if (entry.id == id) {
            entry.in_use = false;
            return;
        }
    }
}

uint64_t RsxBufferManager::EvictUnused(uint64_t bytes_needed, uint64_t current_frame) {
    uint64_t freed = 0;
    auto it = pool_.begin();
    while (it != pool_.end() && freed < bytes_needed) {
        if (!it->in_use && (current_frame == UINT64_MAX || current_frame >= it->last_used_frame + 2)) {
            freed += it->aligned_size_bytes;
            total_bytes_ = (total_bytes_ >= it->aligned_size_bytes) ? (total_bytes_ - it->aligned_size_bytes) : 0;
            MemoryBudget::Instance().Release(MemoryCategory::GpuResource, it->aligned_size_bytes);
            it = pool_.erase(it);
        } else {
            ++it;
        }
    }
    return freed;
}

void RsxBufferManager::Clear() {
    if (total_bytes_ > 0) {
        MemoryBudget::Instance().Release(MemoryCategory::GpuResource, total_bytes_);
    }
    total_bytes_ = 0;
    pool_.clear();
}

} // namespace rpcs3_wasm::rsx
