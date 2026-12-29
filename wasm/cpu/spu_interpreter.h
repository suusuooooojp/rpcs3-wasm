#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <vector>

namespace rpcs3_wasm {

// PS3 SPU Local Store is strictly 256 KiB.
inline constexpr uint32_t kSpuLocalStoreSize = 256u * 1024u;
inline constexpr uint32_t kSpuLsMask = kSpuLocalStoreSize - 1u;

// MFC DMA Command codes matching Cell BE / RPCS3 MFC.h
inline constexpr uint32_t MFC_PUT_CMD      = 0x20u;
inline constexpr uint32_t MFC_PUTB_CMD     = 0x21u;
inline constexpr uint32_t MFC_PUTF_CMD     = 0x22u;
inline constexpr uint32_t MFC_PUTL_CMD     = 0x24u;
inline constexpr uint32_t MFC_PUTLB_CMD    = 0x25u;
inline constexpr uint32_t MFC_PUTLF_CMD    = 0x26u;
inline constexpr uint32_t MFC_PUTR_CMD     = 0x30u;
inline constexpr uint32_t MFC_PUTRB_CMD    = 0x31u;
inline constexpr uint32_t MFC_PUTRF_CMD    = 0x32u;
inline constexpr uint32_t MFC_PUTS_CMD     = 0x28u;
inline constexpr uint32_t MFC_GET_CMD      = 0x40u;
inline constexpr uint32_t MFC_GETB_CMD     = 0x41u;
inline constexpr uint32_t MFC_GETF_CMD     = 0x42u;
inline constexpr uint32_t MFC_GETL_CMD     = 0x44u;
inline constexpr uint32_t MFC_GETLB_CMD    = 0x45u;
inline constexpr uint32_t MFC_GETLF_CMD    = 0x46u;
inline constexpr uint32_t MFC_GETS_CMD     = 0x48u;
inline constexpr uint32_t MFC_SNDSIG_CMD   = 0xA0u;
inline constexpr uint32_t MFC_SNDSIGB_CMD  = 0xA1u;
inline constexpr uint32_t MFC_SNDSIGF_CMD  = 0xA2u;
inline constexpr uint32_t MFC_PUTLLUC_CMD  = 0xB0u;
inline constexpr uint32_t MFC_PUTLLC_CMD   = 0xB4u;
inline constexpr uint32_t MFC_BARRIER_CMD  = 0xC0u;
inline constexpr uint32_t MFC_EIEIO_CMD    = 0xC8u;
inline constexpr uint32_t MFC_SYNC_CMD     = 0xCCu;
inline constexpr uint32_t MFC_GETLLAR_CMD  = 0xD0u;

// MFC atomic status codes (rpcs3/Emu/Cell/MFC.h)
inline constexpr uint32_t MFC_PUTLLC_SUCCESS  = 0u;
inline constexpr uint32_t MFC_PUTLLC_FAILURE  = 1u;
inline constexpr uint32_t MFC_PUTLLUC_SUCCESS = 2u;
inline constexpr uint32_t MFC_GETLLAR_SUCCESS = 4u;

// SPU channel IDs matching upstream rpcs3/Emu/Cell/SPUThread.h
inline constexpr uint32_t SPU_RdEventStat  = 0u;
inline constexpr uint32_t SPU_WrEventMask  = 1u;
inline constexpr uint32_t SPU_WrEventAck   = 2u;
inline constexpr uint32_t SPU_RdSigNotify1 = 3u;
inline constexpr uint32_t SPU_RdSigNotify2 = 4u;
inline constexpr uint32_t SPU_WrDec          = 7u;
inline constexpr uint32_t SPU_RdDec          = 8u;
inline constexpr uint32_t SPU_RdEventMask    = 11u;
inline constexpr uint32_t MFC_RdTagMask      = 12u;
inline constexpr uint32_t SPU_RdMachStat     = 13u;
inline constexpr uint32_t MFC_WrTagUpdate    = 23u;
inline constexpr uint32_t MFC_RdTagStat      = 24u;
inline constexpr uint32_t MFC_RdListStallStat = 25u;
inline constexpr uint32_t MFC_WrListStallAck = 26u;
inline constexpr uint32_t MFC_RdAtomicStat   = 27u;
inline constexpr uint32_t SPU_WrOutMbox      = 28u;
inline constexpr uint32_t SPU_RdInMbox       = 29u;
inline constexpr uint32_t SPU_WrOutIntrMbox  = 30u;

inline constexpr uint32_t kSpuInMboxDepth  = 4u;
inline constexpr uint32_t kSpuOutMboxDepth = 1u;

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
    V128     fpscr = {};

    // MFC channel staging registers
    uint32_t mfc_lsa = 0;
    uint32_t mfc_ea_high = 0;
    uint32_t mfc_ea_low = 0;
    uint32_t mfc_size = 0;
    uint32_t mfc_tag = 0;
    uint32_t mfc_tag_mask = 0;
    uint32_t mfc_tag_status = 0;
    uint32_t mfc_tag_update_mode = 0;
    uint32_t mfc_list_stall_stat = 0;
    uint32_t mfc_atomic_status = 0;
    bool     mfc_atomic_status_pending = false;
    uint32_t event_status = 0;
    uint32_t event_mask = 0;
    uint32_t decrementer = 0;
    bool     decrementer_running = false;
    uint32_t mach_stat = 0;
    uint32_t srr0 = 0;
    bool     interrupts_enabled = false;

    // Mailboxes (Cell BE depths: 4 inbound, 1 outbound, 1 outbound interrupt)
    uint32_t in_mbox[kSpuInMboxDepth] = {};
    uint32_t in_mbox_head = 0;
    uint32_t in_mbox_count = 0;
    uint32_t out_mbox = 0;
    uint32_t out_mbox_count = 0;
    uint32_t out_intr_mbox = 0;
    uint32_t out_intr_mbox_count = 0;

    // Signal notification channels
    uint32_t sig_notify1 = 0;
    uint32_t sig_notify2 = 0;
    bool sig_notify1_pending = false;
    bool sig_notify2_pending = false;
    bool sig_notify1_or_mode = false;
    bool sig_notify2_or_mode = false;

    uint64_t executed_instructions = 0;
    uint64_t hot_blocks_detected = 0;
    uint64_t dma_transfers = 0;
    uint64_t dma_bytes_transferred = 0;
    uint64_t dma_list_entries = 0;
    uint64_t atomic_ops = 0;
    uint64_t atomic_failures = 0;
};

class SpuInterpreter {
public:
    static constexpr size_t kBasicBlockTableSize = 1024; // Power of 2 (4 KiB profiler table)
    static constexpr uint32_t kHotBlockThreshold = 64u;

    SpuInterpreter();
    ~SpuInterpreter();

    void Reset();
    void AttachMainMemory(uint8_t* ptr, uint32_t size);

    bool LoadLocalStore(uint32_t ls_addr, const uint8_t* data, size_t size);
    bool ReadLsBe32(uint32_t ls_addr, uint32_t& out) const;
    bool WriteLsBe32(uint32_t ls_addr, uint32_t value);

    // PPU-side mailbox & signal helpers
    bool PushInMbox(uint32_t val);
    bool PopOutMbox(uint32_t& out);
    uint32_t InMboxCount() const { return state_.in_mbox_count; }
    uint32_t OutMboxCount() const { return state_.out_mbox_count; }
    void SetSignal1Mode(bool or_mode) { state_.sig_notify1_or_mode = or_mode; }
    void SetSignal2Mode(bool or_mode) { state_.sig_notify2_or_mode = or_mode; }
    void WriteSignal1(uint32_t val);
    void WriteSignal2(uint32_t val);

    // Direct MFC DMA & List DMA transfer helpers (also triggered via WRCH MFC_Cmd).
    bool ExecuteMfcDma(const MfcCommand& cmd);
    bool ExecuteMfcListDma(const MfcCommand& cmd);

    bool Step();
    uint64_t Run(uint64_t max_instructions);
    uint64_t RunBasicBlock(uint64_t max_instructions);
    uint32_t BasicBlockHitCount(uint32_t pc) const;

    SpuState& State() { return state_; }
    const SpuState& State() const { return state_; }
    uint8_t* LocalStore() { return local_store_.data(); }
    const uint8_t* LocalStore() const { return local_store_.data(); }

private:
    SpuState state_;
    std::vector<uint8_t> local_store_;
    std::vector<uint32_t> bb_hits_;
    uint8_t* main_mem_ = nullptr;
    uint32_t main_mem_size_ = 0;
};

} // namespace rpcs3_wasm
