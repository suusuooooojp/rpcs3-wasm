#include "graphics/rsx_webgpu/rsx_sync.h"

namespace rpcs3_wasm::rsx {

uint64_t RsxSyncManager::SignalFence() {
    return next_fence_++;
}

void RsxSyncManager::MarkFenceCompleted(uint64_t fence) {
    if (fence > completed_fence_) {
        completed_fence_ = fence;
    }
}

void RsxSyncManager::WriteSemaphore(uint32_t offset, uint32_t value) {
    semaphores_[offset] = value;
}

uint32_t RsxSyncManager::ReadSemaphore(uint32_t offset) const {
    auto it = semaphores_.find(offset);
    return it == semaphores_.end() ? 0u : it->second;
}

void RsxSyncManager::Reset() {
    next_fence_ = 1;
    completed_fence_ = 0;
    semaphores_.clear();
}

} // namespace rpcs3_wasm::rsx
