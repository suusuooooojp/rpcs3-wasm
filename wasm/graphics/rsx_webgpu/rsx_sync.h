#pragma once

#include <cstdint>
#include <unordered_map>

namespace rpcs3_wasm::rsx {

class RsxSyncManager {
public:
    uint64_t SignalFence();
    uint64_t LastCompletedFence() const { return completed_fence_; }
    void MarkFenceCompleted(uint64_t fence);

    void WriteSemaphore(uint32_t offset, uint32_t value);
    uint32_t ReadSemaphore(uint32_t offset) const;

    void Reset();

private:
    uint64_t next_fence_ = 1;
    uint64_t completed_fence_ = 0;
    std::unordered_map<uint32_t, uint32_t> semaphores_;
};

} // namespace rpcs3_wasm::rsx
