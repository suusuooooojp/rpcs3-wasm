#include "cpu/ppu_jit_ir.h"

#include <cstring>

namespace rpcs3_wasm {
namespace {

inline uint32_t ReadBe32Raw(const uint8_t* mem, uint32_t addr) {
    return (static_cast<uint32_t>(mem[addr]) << 24) |
           (static_cast<uint32_t>(mem[addr + 1]) << 16) |
           (static_cast<uint32_t>(mem[addr + 2]) << 8) |
           static_cast<uint32_t>(mem[addr + 3]);
}

inline void WriteBe32Raw(uint8_t* mem, uint32_t addr, uint32_t v) {
    mem[addr]     = static_cast<uint8_t>((v >> 24) & 0xFFu);
    mem[addr + 1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    mem[addr + 2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    mem[addr + 3] = static_cast<uint8_t>(v & 0xFFu);
}

inline uint64_t ReadBe64Raw(const uint8_t* mem, uint32_t addr) {
    return (static_cast<uint64_t>(ReadBe32Raw(mem, addr)) << 32) |
           static_cast<uint64_t>(ReadBe32Raw(mem, addr + 4));
}

inline void WriteBe64Raw(uint8_t* mem, uint32_t addr, uint64_t v) {
    WriteBe32Raw(mem, addr, static_cast<uint32_t>(v >> 32));
    WriteBe32Raw(mem, addr + 4, static_cast<uint32_t>(v & 0xFFFFFFFFu));
}

inline uint32_t Rotl32(uint32_t x, uint32_t s) {
    return s == 0 ? x : ((x << s) | (x >> (32u - s)));
}

inline uint32_t BuildMask32(uint32_t mb, uint32_t me) {
    uint32_t m = 0;
    if (mb <= me) {
        for (uint32_t i = mb; i <= me; ++i) m |= (0x80000000u >> i);
    } else {
        for (uint32_t i = mb; i < 32u; ++i) m |= (0x80000000u >> i);
        for (uint32_t i = 0; i <= me; ++i) m |= (0x80000000u >> i);
    }
    return m;
}

inline void SetCrFieldSigned(uint32_t& cr, uint32_t bf, int64_t a, int64_t b, uint32_t xer) {
    uint32_t c = (a < b) ? 0x8u : ((a > b) ? 0x4u : 0x2u);
    if (xer & 0x80000000u) c |= 0x1u; // SO
    const uint32_t shift = (7u - bf) * 4u;
    cr = (cr & ~(0xFu << shift)) | (c << shift);
}

inline void SetCrFieldUnsigned(uint32_t& cr, uint32_t bf, uint64_t a, uint64_t b, uint32_t xer) {
    uint32_t c = (a < b) ? 0x8u : ((a > b) ? 0x4u : 0x2u);
    if (xer & 0x80000000u) c |= 0x1u; // SO
    const uint32_t shift = (7u - bf) * 4u;
    cr = (cr & ~(0xFu << shift)) | (c << shift);
}

inline void SetCr0(uint32_t& cr, int64_t v, uint32_t xer) {
    SetCrFieldSigned(cr, 0u, v, 0, xer);
}

inline bool EvalBranchCond(uint32_t bo, uint32_t bi, uint32_t cr, uint64_t& ctr) {
    const bool ctr_ok = ((bo & 0x04u) != 0u) || ((--ctr != 0u) != ((bo & 0x02u) != 0u));
    const uint32_t cr_bit = (cr >> (31u - bi)) & 1u;
    const bool cond_ok = ((bo & 0x10u) != 0u) || (cr_bit == ((bo >> 3) & 1u));
    return ctr_ok && cond_ok;
}

bool DecodeToIr(uint32_t pc, uint32_t raw, PpuIrOp& out, bool& is_terminator) {
    out = {};
    out.pc = pc;
    is_terminator = false;
    const uint8_t op = static_cast<uint8_t>((raw >> 26) & 0x3Fu);
    out.rd = static_cast<uint8_t>((raw >> 21) & 0x1Fu);
    out.ra = static_cast<uint8_t>((raw >> 16) & 0x1Fu);
    out.rb = static_cast<uint8_t>((raw >> 11) & 0x1Fu);
    out.flags = static_cast<uint8_t>((raw & 1u) ? 1u : 0u);
    out.imm = static_cast<int32_t>(static_cast<int16_t>(raw & 0xFFFFu));

    switch (op) {
        case 14: out.kind = PpuIrKind::Addi; return true;
        case 15: out.kind = PpuIrKind::Addis; return true;
        case 24: out.kind = PpuIrKind::Ori; out.imm = static_cast<int32_t>(raw & 0xFFFFu); return true;
        case 26: out.kind = PpuIrKind::Xori; out.imm = static_cast<int32_t>(raw & 0xFFFFu); return true;
        case 28: out.kind = PpuIrKind::AndiRc; out.imm = static_cast<int32_t>(raw & 0xFFFFu); return true;
        case 21: {
            out.kind = PpuIrKind::Rlwinm;
            out.rc = static_cast<uint8_t>((raw >> 11) & 0x1Fu); // SH
            out.mb = static_cast<uint8_t>((raw >> 6) & 0x1Fu);  // MB
            out.me = static_cast<uint8_t>((raw >> 1) & 0x1Fu);  // ME
            return true;
        }
        case 10: {
            out.kind = PpuIrKind::Cmplwi;
            out.rc = static_cast<uint8_t>((raw >> 23) & 0x7u); // BF
            out.imm = static_cast<int32_t>(raw & 0xFFFFu);
            return true;
        }
        case 11: {
            out.kind = PpuIrKind::Cmpwi;
            out.rc = static_cast<uint8_t>((raw >> 23) & 0x7u); // BF
            return true;
        }
        case 34: out.kind = PpuIrKind::Lbz; return true;
        case 38: out.kind = PpuIrKind::Stb; return true;
        case 32: out.kind = PpuIrKind::Lwz; return true;
        case 36: out.kind = PpuIrKind::Stw; return true;
        case 58:
            if ((raw & 3u) == 0u) {
                out.kind = PpuIrKind::Ld;
                out.imm = static_cast<int32_t>(static_cast<int16_t>(raw & 0xFFFCu));
                return true;
            }
            return false;
        case 62:
            if ((raw & 3u) == 0u) {
                out.kind = PpuIrKind::Std;
                out.imm = static_cast<int32_t>(static_cast<int16_t>(raw & 0xFFFCu));
                return true;
            }
            return false;
        case 18: { // B / BL / BA / BLA
            int32_t li = static_cast<int32_t>(raw & 0x03FFFFFCu);
            if (li & 0x02000000) li |= ~0x03FFFFFF;
            const bool aa = (raw & 2u) != 0u;
            const bool lk = (raw & 1u) != 0u;
            out.kind = PpuIrKind::BranchUncond;
            out.flags = lk ? 2u : 0u;
            out.target_pc = aa ? static_cast<uint32_t>(li) : (pc + static_cast<uint32_t>(li));
            is_terminator = true;
            return true;
        }
        case 16: { // BC
            int32_t bd = static_cast<int32_t>(static_cast<int16_t>(raw & 0xFFFCu));
            const bool aa = (raw & 2u) != 0u;
            const bool lk = (raw & 1u) != 0u;
            out.kind = PpuIrKind::BranchCond;
            out.rc = static_cast<uint8_t>((raw >> 21) & 0x1Fu); // BO
            out.me = static_cast<uint8_t>((raw >> 16) & 0x1Fu); // BI
            out.flags = lk ? 2u : 0u;
            out.target_pc = aa ? static_cast<uint32_t>(bd) : (pc + static_cast<uint32_t>(bd));
            is_terminator = true;
            return true;
        }
        case 19: {
            const uint16_t xo = static_cast<uint16_t>((raw >> 1) & 0x3FFu);
            if (xo == 16u) { // BCLR / BLR
                out.kind = PpuIrKind::BranchLr;
                out.rc = static_cast<uint8_t>((raw >> 21) & 0x1Fu); // BO
                out.me = static_cast<uint8_t>((raw >> 16) & 0x1Fu); // BI
                out.flags = (raw & 1u) ? 2u : 0u;
                is_terminator = true;
                return true;
            }
            return false;
        }
        case 31: {
            const uint16_t xo = static_cast<uint16_t>((raw >> 1) & 0x3FFu);
            switch (xo) {
                case 266: out.kind = PpuIrKind::Add; return true;
                case 40:  out.kind = PpuIrKind::Subf; return true;
                case 444: out.kind = PpuIrKind::Or; return true;
                case 28:  out.kind = PpuIrKind::And; return true;
                case 316: out.kind = PpuIrKind::Xor; return true;
                case 0:
                    out.kind = PpuIrKind::Cmpw;
                    out.rc = static_cast<uint8_t>((raw >> 23) & 0x7u);
                    return true;
                case 32:
                    out.kind = PpuIrKind::Cmplw;
                    out.rc = static_cast<uint8_t>((raw >> 23) & 0x7u);
                    return true;
                default: return false;
            }
        }
        default:
            return false;
    }
}

} // namespace

const PpuCompiledBlock* PpuJitIr::CompileBlock(const PpuInterpreter& ppu, uint32_t entry_pc) {
    auto it = cache_.find(entry_pc);
    if (it != cache_.end()) {
        return &it->second;
    }
    if (cache_.size() >= kMaxCachedBlocks) {
        cache_.clear();
        min_code_addr_ = 0xFFFFFFFFu;
        max_code_addr_ = 0;
        stats_.invalidations++;
    }

    const uint8_t* mem = ppu.MemoryData();
    const uint32_t mem_size = ppu.MemorySize();
    if (!mem || entry_pc + 4u > mem_size) {
        return nullptr;
    }

    PpuCompiledBlock blk;
    blk.entry_pc = entry_pc;
    blk.ops.reserve(16);

    uint32_t pc = entry_pc;
    for (size_t i = 0; i < kMaxBlockInsns; ++i) {
        if (pc + 4u > mem_size) break;
        const uint32_t raw = ReadBe32Raw(mem, pc);
        PpuIrOp op;
        bool term = false;
        if (!DecodeToIr(pc, raw, op, term)) {
            op = {};
            op.kind = PpuIrKind::FallbackStep;
            op.pc = pc;
            blk.ops.push_back(op);
            pc += 4u;
            break;
        }
        blk.ops.push_back(op);
        pc += 4u;
        if (term) break;
    }
    if (blk.ops.empty()) return nullptr;
    blk.end_pc = pc;
    const uint32_t blk_start = blk.entry_pc;
    const uint32_t blk_end = blk.end_pc;

    auto [inserted, ok] = cache_.emplace(entry_pc, std::move(blk));
    if (!ok) return nullptr;
    if (blk_start < min_code_addr_) min_code_addr_ = blk_start;
    if (blk_end > max_code_addr_) max_code_addr_ = blk_end;
    stats_.compiled_blocks++;
    return &inserted->second;
}

uint64_t PpuJitIr::Execute(PpuInterpreter& ppu, uint64_t max_insns) {
    uint64_t executed = 0;
    uint8_t* mem = ppu.MemoryData();
    const uint32_t mem_size = ppu.MemorySize();
    auto& st = ppu.State();

    while (executed < max_insns) {
        if (st.trap_reason == PpuTrapReason::Halted ||
            st.trap_reason == PpuTrapReason::TrapInstruction ||
            st.trap_reason == PpuTrapReason::UnimplementedOpcode ||
            st.trap_reason == PpuTrapReason::MemoryFault) {
            break;
        }

        const uint32_t entry_pc = st.cia;
        auto it = cache_.find(entry_pc);
        const PpuCompiledBlock* blk = (it != cache_.end()) ? &it->second : CompileBlock(ppu, entry_pc);
        if (!blk || blk->ops.empty()) {
            if (!ppu.Step()) break;
            executed++;
            stats_.fallback_steps++;
            continue;
        }

        const_cast<PpuCompiledBlock*>(blk)->exec_count++;
        stats_.jit_block_entries++;

        const PpuIrOp* ops = blk->ops.data();
        const size_t n = blk->ops.size();
        size_t i = 0;

#if defined(__clang__) || defined(__GNUC__)
        static const void* dispatch_table[] = {
            &&L_Addi, &&L_Addis, &&L_Ori, &&L_Xori, &&L_AndiRc, &&L_Rlwinm,
            &&L_Cmpwi, &&L_Cmplwi, &&L_Add, &&L_Subf, &&L_Or, &&L_And, &&L_Xor,
            &&L_Cmpw, &&L_Cmplw, &&L_Lbz, &&L_Stb, &&L_Lwz, &&L_Stw, &&L_Ld, &&L_Std,
            &&L_BranchUncond, &&L_BranchCond, &&L_BranchLr, &&L_FallbackStep
        };
        #define JIT_NEXT()                                        \
            do {                                                  \
                executed++;                                       \
                st.executed_instructions++;                       \
                stats_.jit_insns_executed++;                      \
                if (++i >= n || executed >= max_insns) goto L_BlockDone; \
                goto *dispatch_table[static_cast<size_t>(ops[i].kind)]; \
            } while (0)

        goto *dispatch_table[static_cast<size_t>(ops[0].kind)];

    L_Addi: {
        const auto& op = ops[i];
        const uint64_t base = (op.ra == 0) ? 0ULL : st.gpr[op.ra];
        st.gpr[op.rd] = base + static_cast<uint64_t>(static_cast<int64_t>(op.imm));
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Addis: {
        const auto& op = ops[i];
        const uint64_t base = (op.ra == 0) ? 0ULL : st.gpr[op.ra];
        st.gpr[op.rd] = base + static_cast<uint64_t>(static_cast<int64_t>(op.imm) << 16);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Ori: {
        const auto& op = ops[i];
        st.gpr[op.ra] = st.gpr[op.rd] | static_cast<uint32_t>(op.imm);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Xori: {
        const auto& op = ops[i];
        st.gpr[op.ra] = st.gpr[op.rd] ^ static_cast<uint32_t>(op.imm);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_AndiRc: {
        const auto& op = ops[i];
        const uint64_t res = st.gpr[op.rd] & static_cast<uint32_t>(op.imm);
        st.gpr[op.ra] = res;
        SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Rlwinm: {
        const auto& op = ops[i];
        const uint32_t res = Rotl32(static_cast<uint32_t>(st.gpr[op.rd]), op.rc) & BuildMask32(op.mb, op.me);
        st.gpr[op.ra] = res;
        if (op.flags & 1u) SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Cmpwi: {
        const auto& op = ops[i];
        SetCrFieldSigned(st.cr, op.rc, static_cast<int32_t>(st.gpr[op.ra]), op.imm, st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Cmplwi: {
        const auto& op = ops[i];
        SetCrFieldUnsigned(st.cr, op.rc, static_cast<uint32_t>(st.gpr[op.ra]), static_cast<uint32_t>(op.imm), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Add: {
        const auto& op = ops[i];
        const uint64_t res = st.gpr[op.ra] + st.gpr[op.rb];
        st.gpr[op.rd] = res;
        if (op.flags & 1u) SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Subf: {
        const auto& op = ops[i];
        const uint64_t res = st.gpr[op.rb] - st.gpr[op.ra];
        st.gpr[op.rd] = res;
        if (op.flags & 1u) SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Or: {
        const auto& op = ops[i];
        const uint64_t res = st.gpr[op.rd] | st.gpr[op.rb];
        st.gpr[op.ra] = res;
        if (op.flags & 1u) SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_And: {
        const auto& op = ops[i];
        const uint64_t res = st.gpr[op.rd] & st.gpr[op.rb];
        st.gpr[op.ra] = res;
        if (op.flags & 1u) SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Xor: {
        const auto& op = ops[i];
        const uint64_t res = st.gpr[op.rd] ^ st.gpr[op.rb];
        st.gpr[op.ra] = res;
        if (op.flags & 1u) SetCr0(st.cr, static_cast<int64_t>(res), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Cmpw: {
        const auto& op = ops[i];
        SetCrFieldSigned(st.cr, op.rc, static_cast<int32_t>(st.gpr[op.ra]), static_cast<int32_t>(st.gpr[op.rb]), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Cmplw: {
        const auto& op = ops[i];
        SetCrFieldUnsigned(st.cr, op.rc, static_cast<uint32_t>(st.gpr[op.ra]), static_cast<uint32_t>(st.gpr[op.rb]), st.xer);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Lbz: {
        const auto& op = ops[i];
        const uint32_t ea = static_cast<uint32_t>((op.ra == 0 ? 0ULL : st.gpr[op.ra]) + static_cast<int64_t>(op.imm));
        if (ea >= mem_size) { st.trap_reason = PpuTrapReason::MemoryFault; st.trap_info = ea; goto L_BlockDone; }
        st.gpr[op.rd] = mem[ea];
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Stb: {
        const auto& op = ops[i];
        const uint32_t ea = static_cast<uint32_t>((op.ra == 0 ? 0ULL : st.gpr[op.ra]) + static_cast<int64_t>(op.imm));
        if (ea >= mem_size) { st.trap_reason = PpuTrapReason::MemoryFault; st.trap_info = ea; goto L_BlockDone; }
        mem[ea] = static_cast<uint8_t>(st.gpr[op.rd] & 0xFFu);
        st.cia = op.pc + 4u;
        if (ea < max_code_addr_ && (ea + 1u) > min_code_addr_ && InvalidateRange(ea, 1u) > 0u) {
            executed++; st.executed_instructions++; stats_.jit_insns_executed++;
            return executed;
        }
        JIT_NEXT();
    }
    L_Lwz: {
        const auto& op = ops[i];
        const uint32_t ea = static_cast<uint32_t>((op.ra == 0 ? 0ULL : st.gpr[op.ra]) + static_cast<int64_t>(op.imm));
        if (ea + 4u > mem_size) { st.trap_reason = PpuTrapReason::MemoryFault; st.trap_info = ea; goto L_BlockDone; }
        st.gpr[op.rd] = ReadBe32Raw(mem, ea);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Stw: {
        const auto& op = ops[i];
        const uint32_t ea = static_cast<uint32_t>((op.ra == 0 ? 0ULL : st.gpr[op.ra]) + static_cast<int64_t>(op.imm));
        if (ea + 4u > mem_size) { st.trap_reason = PpuTrapReason::MemoryFault; st.trap_info = ea; goto L_BlockDone; }
        WriteBe32Raw(mem, ea, static_cast<uint32_t>(st.gpr[op.rd]));
        st.cia = op.pc + 4u;
        if (ea < max_code_addr_ && (ea + 4u) > min_code_addr_ && InvalidateRange(ea, 4u) > 0u) {
            executed++; st.executed_instructions++; stats_.jit_insns_executed++;
            return executed;
        }
        JIT_NEXT();
    }
    L_Ld: {
        const auto& op = ops[i];
        const uint32_t ea = static_cast<uint32_t>((op.ra == 0 ? 0ULL : st.gpr[op.ra]) + static_cast<int64_t>(op.imm));
        if (ea + 8u > mem_size) { st.trap_reason = PpuTrapReason::MemoryFault; st.trap_info = ea; goto L_BlockDone; }
        st.gpr[op.rd] = ReadBe64Raw(mem, ea);
        st.cia = op.pc + 4u;
        JIT_NEXT();
    }
    L_Std: {
        const auto& op = ops[i];
        const uint32_t ea = static_cast<uint32_t>((op.ra == 0 ? 0ULL : st.gpr[op.ra]) + static_cast<int64_t>(op.imm));
        if (ea + 8u > mem_size) { st.trap_reason = PpuTrapReason::MemoryFault; st.trap_info = ea; goto L_BlockDone; }
        WriteBe64Raw(mem, ea, st.gpr[op.rd]);
        st.cia = op.pc + 4u;
        if (ea < max_code_addr_ && (ea + 8u) > min_code_addr_ && InvalidateRange(ea, 8u) > 0u) {
            executed++; st.executed_instructions++; stats_.jit_insns_executed++;
            return executed;
        }
        JIT_NEXT();
    }
    L_BranchUncond: {
        const auto& op = ops[i];
        if (op.flags & 2u) st.lr = op.pc + 4u;
        st.cia = op.target_pc;
        executed++;
        st.executed_instructions++;
        stats_.jit_insns_executed++;
        goto L_BlockDone;
    }
    L_BranchCond: {
        const auto& op = ops[i];
        if (op.flags & 2u) st.lr = op.pc + 4u;
        st.cia = EvalBranchCond(op.rc, op.me, st.cr, st.ctr) ? op.target_pc : (op.pc + 4u);
        executed++;
        st.executed_instructions++;
        stats_.jit_insns_executed++;
        goto L_BlockDone;
    }
    L_BranchLr: {
        const auto& op = ops[i];
        const uint32_t target = static_cast<uint32_t>(st.lr & ~3ULL);
        if (op.flags & 2u) st.lr = op.pc + 4u;
        st.cia = EvalBranchCond(op.rc, op.me, st.cr, st.ctr) ? target : (op.pc + 4u);
        executed++;
        st.executed_instructions++;
        stats_.jit_insns_executed++;
        goto L_BlockDone;
    }
    L_FallbackStep: {
        st.cia = ops[i].pc;
        if (!ppu.Step()) return executed;
        executed++;
        stats_.fallback_steps++;
        goto L_BlockDone;
    }
    L_BlockDone:
        #undef JIT_NEXT
        continue;
#else
        for (; i < n && executed < max_insns; ++i) {
            st.cia = ops[i].pc;
            if (!ppu.Step()) break;
            executed++;
            stats_.fallback_steps++;
        }
#endif
    }
    return executed;
}

size_t PpuJitIr::InvalidateRange(uint32_t addr, uint32_t size) {
    if (size == 0) return 0;
    const uint64_t end = static_cast<uint64_t>(addr) + size;
    size_t removed = 0;
    for (auto it = cache_.begin(); it != cache_.end(); ) {
        const auto& b = it->second;
        if (static_cast<uint64_t>(b.entry_pc) < end && static_cast<uint64_t>(b.end_pc) > addr) {
            it = cache_.erase(it);
            removed++;
        } else {
            ++it;
        }
    }
    if (cache_.empty()) {
        min_code_addr_ = 0xFFFFFFFFu;
        max_code_addr_ = 0;
    }
    stats_.invalidations += removed;
    return removed;
}

void PpuJitIr::Clear() {
    cache_.clear();
    min_code_addr_ = 0xFFFFFFFFu;
    max_code_addr_ = 0;
    stats_ = {};
}

} // namespace rpcs3_wasm
