#pragma once

#include <cstdint>
#include <vector>

namespace rpcs3_wasm::rsx {

enum class RsxBufferUsage : uint32_t {
    Vertex = 0,
    Index = 1,
    Uniform = 2,
    Storage = 3
};

struct RsxBufferEntry {
    uint64_t id = 0;
    RsxBufferUsage usage = RsxBufferUsage::Vertex;
    uint64_t size_bytes = 0;
    uint64_t aligned_size_bytes = 0;
    uint64_t last_used_frame = 0;
    bool in_use = false;
};

class RsxBufferManager {
public:
    RsxBufferManager();
    ~RsxBufferManager();

    // Aligns sizes to WebGPU requirements (256 bytes for uniform buffers, 4 bytes otherwise).
    static uint64_t AlignSize(RsxBufferUsage usage, uint64_t raw_size);

    uint64_t AcquireBuffer(RsxBufferUsage usage, uint64_t raw_size, uint64_t current_frame);
    void ReleaseBuffer(uint64_t id);
    uint64_t EvictUnused(uint64_t bytes_needed, uint64_t current_frame);
    void Clear();

    uint64_t TotalAllocatedBytes() const { return total_bytes_; }
    size_t BufferCount() const { return pool_.size(); }

private:
    uint64_t next_id_ = 1;
    uint64_t total_bytes_ = 0;
    std::vector<RsxBufferEntry> pool_;
};

} // namespace rpcs3_wasm::rsx
