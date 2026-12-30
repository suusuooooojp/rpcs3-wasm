#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm {

enum class PpuIrKind : uint8_t {
    Addi = 0,
    Addis,
    Ori,
    Xori,
    AndiRc,
    Rlwinm,
    Cmpwi,
    Cmplwi,
    Add,
    Subf,
    Or,
    And,
    Xor,
    Cmpw,
    Cmplw,
    Lbz,
    Stb,
    Lwz,
    Stw,
    Ld,
    Std,
    BranchUncond,
    BranchCond,
    BranchLr,
    FallbackStep,
};

struct PpuIrOp {
    PpuIrKind kind = PpuIrKind::FallbackStep;
    uint8_t   rd = 0;
    uint8_t   ra = 0;
    uint8_t   rb = 0;
    uint8_t   rc = 0;     // sh/bo/crfd
    uint8_t   me = 0;     // me/bi
    uint8_t   flags = 0;  // bit0=Rc, bit1=LK
    uint8_t   mb = 0;
    int32_t   imm = 0;
    uint32_t  pc = 0;
    uint32_t  target_pc = 0;
};

struct PpuCompiledBlock {
    uint32_t entry_pc = 0;
    uint32_t end_pc = 0;          // Exclusive end byte address (for invalidation)
    uint64_t exec_count = 0;
    std::vector<PpuIrOp> ops;
};

struct PpuJitStats {
    uint64_t compiled_blocks = 0;
    uint64_t jit_block_entries = 0;
    uint64_t jit_insns_executed = 0;
    uint64_t fallback_steps = 0;
    uint64_t invalidations = 0;
};

// Direct-threaded IR Micro-JIT for hot PPU basic blocks.
// Operates strictly within WebAssembly CSP constraints (no native mmap/PROT_EXEC).
class PpuJitIr {
public:
    static constexpr size_t kMaxBlockInsns = 64;
    static constexpr size_t kMaxCachedBlocks = 2048;

    // Compile a basic block starting at `entry_pc` from PPU guest memory.
    const PpuCompiledBlock* CompileBlock(const PpuInterpreter& ppu, uint32_t entry_pc);

    // Execute up to `max_insns` starting at `ppu.State().cia`, chaining between compiled blocks.
    uint64_t Execute(PpuInterpreter& ppu, uint64_t max_insns);

    // Invalidate any compiled block overlapping [addr, addr + size) (e.g., SMC or PRX unload).
    size_t InvalidateRange(uint32_t addr, uint32_t size);

    void Clear();

    const PpuJitStats& Stats() const { return stats_; }
    size_t CachedBlockCount() const { return cache_.size(); }

private:
    std::unordered_map<uint32_t, PpuCompiledBlock> cache_;
    uint32_t min_code_addr_ = 0xFFFFFFFFu;
    uint32_t max_code_addr_ = 0;
    PpuJitStats stats_;
};

} // namespace rpcs3_wasm
