#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace rpcs3_wasm {

// 128-bit VMX / Altivec register matching RPCS3's big-endian lane layout.
struct alignas(16) V128 {
    union {
        uint8_t  u8[16];
        uint16_t u16[8];
        uint32_t u32[4];
        uint64_t u64[2];
        int32_t  s32[4];
        float    f32[4];
        double   f64[2];
    };

    V128() : u64{0, 0} {}
};

// Direct-mapped decoded PPU instruction entry to cut bit-extraction overhead.
struct PpuDecodedInsn {
    uint32_t pc = 0xFFFFFFFFu;
    uint32_t raw = 0;
    uint8_t  op = 0;
    uint8_t  rd = 0;   // RS / RT / RD / BF
    uint8_t  ra = 0;
    uint8_t  rb = 0;
    uint8_t  rc = 0;   // SH / MB / FC
    uint8_t  me = 0;
    uint16_t xo = 0;
    int32_t  simm = 0;
    uint16_t uimm = 0;
    bool     rc_bit = false;
    bool     lk_bit = false;
    bool     aa_bit = false;
};

enum class PpuTrapReason : uint32_t {
    None = 0,
    Syscall = 1,
    TrapInstruction = 2,
    UnimplementedOpcode = 3,
    MemoryFault = 4,
    BudgetStop = 5,
    Halted = 6
};

struct PpuState {
    uint64_t gpr[32] = {};
    double   fpr[32] = {};
    V128     vr[32]  = {};

    uint32_t cr    = 0;
    uint64_t lr    = 0;
    uint64_t ctr   = 0;
    uint32_t xer   = 0;
    uint32_t fpscr = 0;
    uint32_t vscr  = 0;
    uint32_t vrsave = 0;

    uint32_t cia = 0;
    uint32_t nia = 0;

    uint64_t executed_instructions = 0;
    uint64_t decode_cache_hits = 0;
    uint64_t decode_cache_misses = 0;
    uint64_t hot_blocks_detected = 0;

    // PowerPC LL/SC reservation state (LWARX/STWCX., LDARX/STDCX.)
    bool     reservation_valid = false;
    uint32_t reservation_addr = 0;
    uint64_t reservation_epoch = 0;

    PpuTrapReason trap_reason = PpuTrapReason::None;
    uint32_t trap_info = 0; // failing opcode or faulting address
};

class PpuInterpreter {
public:
    static constexpr size_t kDecodeCacheSize = 4096; // Power of 2, bounded memory footprint
    static constexpr size_t kBasicBlockTableSize = 1024; // Power of 2 (4 KiB profiler table)
    static constexpr uint32_t kHotBlockThreshold = 64u;
    static constexpr uint32_t kDefaultMainMemSize = 16u * 1024u * 1024u; // 16 MiB default window

    using SyscallHandler = std::function<int64_t(PpuState&, uint64_t syscall_num)>;

    explicit PpuInterpreter(uint32_t main_mem_size = kDefaultMainMemSize);
    ~PpuInterpreter();

    void Reset();
    bool AllocateMemory(uint32_t size_bytes);
    void AttachExternalMemory(uint8_t* ptr, uint32_t size);
    void SetSyscallHandler(SyscallHandler handler);

    // Memory access (big-endian PS3 layout)
    bool LoadProgram(uint32_t addr, const uint8_t* data, size_t size);
    bool WriteBe32(uint32_t addr, uint32_t value);
    bool WriteBe64(uint32_t addr, uint64_t value);
    bool ReadBe32(uint32_t addr, uint32_t& out) const;
    bool ReadBe64(uint32_t addr, uint64_t& out) const;
    static void InvalidateReservationLine(uint32_t addr);
    uint8_t* MemoryData() { return ext_mem_ ? ext_mem_ : memory_.data(); }
    const uint8_t* MemoryData() const { return ext_mem_ ? ext_mem_ : memory_.data(); }
    uint32_t MemorySize() const { return ext_mem_ ? ext_mem_size_ : static_cast<uint32_t>(memory_.size()); }

    // Execution
    bool Step();
    uint64_t Run(uint64_t max_instructions);
    uint64_t RunBasicBlock(uint64_t max_instructions);
    uint32_t BasicBlockHitCount(uint32_t pc) const;

    // Context switching (clears LL/SC reservation across thread switches)
    void SaveContext(PpuState& out) const;
    void RestoreContext(const PpuState& in);
    void SwitchContext(PpuState& save_out, const PpuState& load_in);
    uint64_t ContextSwitches() const { return context_switches_; }

    // Cache management (for 90% memory budget eviction)
    uint64_t ClearDecodeCache();

    PpuState& State() { return state_; }
    const PpuState& State() const { return state_; }

private:
    uint8_t* MemPtr() { return ext_mem_ ? ext_mem_ : memory_.data(); }
    const uint8_t* MemPtr() const { return ext_mem_ ? ext_mem_ : memory_.data(); }
    size_t MemLen() const { return ext_mem_ ? static_cast<size_t>(ext_mem_size_) : memory_.size(); }

    const PpuDecodedInsn& FetchDecode(uint32_t pc, uint32_t raw);
    void UpdateCr0Signed(int64_t value);
    void UpdateCrFieldSigned(int field, int64_t a, int64_t b);
    void UpdateCrFieldUnsigned(int field, uint64_t a, uint64_t b);
    void UpdateCrFieldFloat(int field, double a, double b);

    bool ExecOpcode19(const PpuDecodedInsn& insn);
    bool ExecOpcode30(const PpuDecodedInsn& insn);
    bool ExecOpcode31(const PpuDecodedInsn& insn);
    bool ExecOpcode59(const PpuDecodedInsn& insn);
    bool ExecOpcode63(const PpuDecodedInsn& insn);
    bool ExecOpcode4(const PpuDecodedInsn& insn);

    PpuState state_;
    std::vector<uint8_t> memory_;
    uint8_t* ext_mem_ = nullptr;
    uint32_t ext_mem_size_ = 0;
    std::vector<PpuDecodedInsn> decode_cache_;
    std::vector<uint32_t> bb_hits_;
    SyscallHandler syscall_handler_;
    uint64_t context_switches_ = 0;
};

} // namespace rpcs3_wasm
