#pragma once

#include "platform/memory_budget.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace rpcs3_wasm {

// Real PlayStation 3 physical memory map constants.
inline constexpr uint32_t kPs3MainRamSize = 256u * 1024u * 1024u; // 256 MiB XDR
inline constexpr uint32_t kPs3RsxVramSize = 256u * 1024u * 1024u; // 256 MiB GDDR3
inline constexpr uint32_t kPs3SpuLsSize   = 256u * 1024u;         // 256 KiB per SPU
inline constexpr uint32_t kPs3MainRamBase = 0x00000000u;
inline constexpr uint32_t kPs3IoMapBase   = 0x10000000u;
inline constexpr uint32_t kPs3RsxLocalBase = 0xC0000000u;

// Sparse 1 MiB-paged 256 MiB GDDR3 RSX Local Memory pool.
// Lazily allocates pages on first write so browser tabs only consume RAM that is actually touched,
// while exposing the full 256 MiB address space (0xC0000000..0xCFFFFFFF).
class RsxVramPool {
public:
    static constexpr uint32_t kPageSize  = 1024u * 1024u; // 1 MiB
    static constexpr uint32_t kPageCount = kPs3RsxVramSize / kPageSize; // 256 pages

    RsxVramPool() = default;
    ~RsxVramPool() { Clear(); }

    RsxVramPool(const RsxVramPool&) = delete;
    RsxVramPool& operator=(const RsxVramPool&) = delete;

    uint32_t TotalSize() const { return kPs3RsxVramSize; }
    uint64_t AllocatedBytes() const { return allocated_bytes_; }
    uint32_t AllocatedPageCount() const { return static_cast<uint32_t>(allocated_bytes_ / kPageSize); }

    void Clear() {
        if (allocated_bytes_ > 0) {
            MemoryBudget::Instance().Release(MemoryCategory::GpuResource, allocated_bytes_);
            allocated_bytes_ = 0;
        }
        for (auto& p : pages_) {
            p.reset();
        }
    }

    bool WriteBytes(uint32_t offset, const uint8_t* src, uint32_t size) {
        if (!src || static_cast<uint64_t>(offset) + size > kPs3RsxVramSize) return false;
        while (size > 0) {
            const uint32_t page_idx = offset / kPageSize;
            const uint32_t in_page  = offset % kPageSize;
            const uint32_t chunk    = (size < (kPageSize - in_page)) ? size : (kPageSize - in_page);
            uint8_t* page = EnsurePage(page_idx);
            if (!page) return false;
            std::memcpy(page + in_page, src, chunk);
            offset += chunk;
            src += chunk;
            size -= chunk;
        }
        return true;
    }

    bool ReadBytes(uint32_t offset, uint8_t* dst, uint32_t size) const {
        if (!dst || static_cast<uint64_t>(offset) + size > kPs3RsxVramSize) return false;
        while (size > 0) {
            const uint32_t page_idx = offset / kPageSize;
            const uint32_t in_page  = offset % kPageSize;
            const uint32_t chunk    = (size < (kPageSize - in_page)) ? size : (kPageSize - in_page);
            const auto& page = pages_[page_idx];
            if (page) {
                std::memcpy(dst, page.get() + in_page, chunk);
            } else {
                std::memset(dst, 0, chunk);
            }
            offset += chunk;
            dst += chunk;
            size -= chunk;
        }
        return true;
    }

    bool WriteBe32(uint32_t offset, uint32_t value) {
        const uint8_t buf[4] = {
            static_cast<uint8_t>((value >> 24) & 0xFFu),
            static_cast<uint8_t>((value >> 16) & 0xFFu),
            static_cast<uint8_t>((value >> 8) & 0xFFu),
            static_cast<uint8_t>(value & 0xFFu),
        };
        return WriteBytes(offset, buf, 4u);
    }

    bool ReadBe32(uint32_t offset, uint32_t& out) const {
        uint8_t buf[4] = {};
        if (!ReadBytes(offset, buf, 4u)) return false;
        out = (static_cast<uint32_t>(buf[0]) << 24) |
              (static_cast<uint32_t>(buf[1]) << 16) |
              (static_cast<uint32_t>(buf[2]) << 8) |
              static_cast<uint32_t>(buf[3]);
        return true;
    }

private:
    uint8_t* EnsurePage(uint32_t page_idx) {
        if (page_idx >= kPageCount) return nullptr;
        if (!pages_[page_idx]) {
            if (!MemoryBudget::Instance().TryReserve(MemoryCategory::GpuResource, kPageSize)) {
                return nullptr;
            }
            pages_[page_idx] = std::make_unique<uint8_t[]>(kPageSize);
            std::memset(pages_[page_idx].get(), 0, kPageSize);
            allocated_bytes_ += kPageSize;
        }
        return pages_[page_idx].get();
    }

    std::array<std::unique_ptr<uint8_t[]>, kPageCount> pages_;
    uint64_t allocated_bytes_ = 0;
};

// Maps between main RAM effective addresses, IO offsets, and RSX local VRAM addresses.
struct Ps3IoMapping {
    uint32_t ea_base = 0;
    uint32_t io_offset = 0;
    uint32_t size = 0;
};

class Ps3AddressTranslator {
public:
    void Reset() { mappings_.clear(); }

    bool MapMainMemory(uint32_t ea, uint32_t io_offset, uint32_t size) {
        if (size == 0 || (static_cast<uint64_t>(ea) + size) > kPs3MainRamSize) return false;
        mappings_.push_back(Ps3IoMapping{ea, io_offset, size});
        return true;
    }

    // cellGcmAddressToOffset equivalent (local VRAM or mapped main RAM).
    bool AddressToOffset(uint32_t ea, uint32_t& out_offset, bool& out_is_local) const {
        if (ea >= kPs3RsxLocalBase && (ea - kPs3RsxLocalBase) < kPs3RsxVramSize) {
            out_offset = ea - kPs3RsxLocalBase;
            out_is_local = true;
            return true;
        }
        for (const auto& m : mappings_) {
            if (ea >= m.ea_base && (ea - m.ea_base) < m.size) {
                out_offset = m.io_offset + (ea - m.ea_base);
                out_is_local = false;
                return true;
            }
        }
        return false;
    }

private:
    std::vector<Ps3IoMapping> mappings_;
};

} // namespace rpcs3_wasm
