#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <vector>

namespace rpcs3_wasm {

// PS3 SPU Local Store is strictly 256 KiB.
inline constexpr uint32_t kSpuLocalStoreSize = 256u * 1024u;
inline constexpr uint32_t kSpuLsMask = kSpuLocalStoreSize - 1u;

// MFC DMA Command codes matching Cell BE / RPCS3 MFC.h
inline constexpr uint32_t MFC_PUT_CMD = 0x20u;
inline constexpr uint32_t MFC_GET_CMD = 0x40u;

enum class SpuStopReason : uint32_t {
    None = 0,
    StopSignal = 1,
    UnimplementedOpcode = 2,
    BudgetStop = 3,
    DmaFault = 4
};

struct MfcCommand {
    uint32_t lsa = 0;
    uint32_t ea_low = 0;
    uint32_t ea_high = 0;
    uint32_t size = 0;
    uint32_t tag = 0;
    uint32_t cmd = 0;
};

struct SpuState {
    V128     gpr[128] = {};
    uint32_t pc = 0;
    uint32_t npc = 0;
    uint32_t stop_code = 0;
    SpuStopReason stop_reason = SpuStopReason::None;

    // MFC channel staging registers
    uint32_t mfc_lsa = 0;
    uint32_t mfc_ea_high = 0;
    uint32_t mfc_ea_low = 0;
    uint32_t mfc_size = 0;
    uint32_t mfc_tag = 0;
    uint32_t mfc_tag_mask = 0;
    uint32_t mfc_tag_status = 0;
    uint32_t event_status = 0;
    uint32_t event_mask = 0;

    uint64_t executed_instructions = 0;
    uint64_t dma_transfers = 0;
    uint64_t dma_bytes_transferred = 0;
};

class SpuInterpreter {
public:
    SpuInterpreter();
    ~SpuInterpreter();

    void Reset();
    void AttachMainMemory(uint8_t* ptr, uint32_t size);

    bool LoadLocalStore(uint32_t ls_addr, const uint8_t* data, size_t size);
    bool ReadLsBe32(uint32_t ls_addr, uint32_t& out) const;
    bool WriteLsBe32(uint32_t ls_addr, uint32_t value);

    // Direct MFC DMA transfer helper (also triggered via WRCH MFC_Cmd).
    bool ExecuteMfcDma(const MfcCommand& cmd);

    bool Step();
    uint64_t Run(uint64_t max_instructions);

    SpuState& State() { return state_; }
    const SpuState& State() const { return state_; }
    uint8_t* LocalStore() { return local_store_.data(); }
    const uint8_t* LocalStore() const { return local_store_.data(); }

private:
    SpuState state_;
    std::vector<uint8_t> local_store_;
    uint8_t* main_mem_ = nullptr;
    uint32_t main_mem_size_ = 0;
};

} // namespace rpcs3_wasm
