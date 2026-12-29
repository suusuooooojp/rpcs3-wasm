#include <atomic>
#include "cpu/spu_interpreter.h"
#include "platform/memory_budget.h"
#include "platform/platform_runtime.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

namespace rpcs3_wasm {

namespace {
// Shared 128-byte cache-line reservation table for SPU MFC_GETLLAR / MFC_PUTLLC / MFC_PUTLLUC.
// Keyed by (ea_low & ~0x7Fu); stores the owning SpuInterpreter pointer.
std::mutex g_spu_res_mu;
std::unordered_map<uint32_t, const void*> g_spu_reservations;
} // namespace

namespace {

inline int32_t sign_extend(uint32_t val, int bits) {
    const int shift = 32 - bits;
    return static_cast<int32_t>(val << shift) >> shift;
}

inline void spu_read_v128_be(const uint8_t* ls, uint32_t addr, V128& dst) {
    addr &= (kSpuLsMask & ~0xFu);
    for (int i = 0; i < 4; ++i) {
        dst.u32[i] = read_be32(ls + addr + i * 4);
    }
}

inline void spu_write_v128_be(uint8_t* ls, uint32_t addr, const V128& src) {
    addr &= (kSpuLsMask & ~0xFu);
    for (int i = 0; i < 4; ++i) {
        write_be32(ls + addr + i * 4, src.u32[i]);
    }
}

inline void spu_add_u32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_i32x4_add(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] + b.u32[i];
#endif
}

inline void spu_sub_u32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_i32x4_sub(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = b.u32[i] - a.u32[i]; // SPU SF is b - a
#endif
}

inline void spu_add_f32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.f32, wasm_f32x4_add(wasm_v128_load(a.f32), wasm_v128_load(b.f32)));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] + b.f32[i];
#endif
}

inline void spu_sub_f32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.f32, wasm_f32x4_sub(wasm_v128_load(a.f32), wasm_v128_load(b.f32)));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] - b.f32[i];
#endif
}

inline void spu_mul_f32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.f32, wasm_f32x4_mul(wasm_v128_load(a.f32), wasm_v128_load(b.f32)));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] * b.f32[i];
#endif
}

inline void spu_fma_f32(V128& dst, const V128& a, const V128& b, const V128& c) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.f32, wasm_f32x4_add(wasm_f32x4_mul(wasm_v128_load(a.f32), wasm_v128_load(b.f32)), wasm_v128_load(c.f32)));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] * b.f32[i] + c.f32[i];
#endif
}

inline void spu_and(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_v128_and(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] & b.u32[i];
#endif
}

inline void spu_or(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_v128_or(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] | b.u32[i];
#endif
}

inline void spu_xor(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_v128_xor(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] ^ b.u32[i];
#endif
}

} // namespace

SpuInterpreter::SpuInterpreter() {
    MemoryBudget::Instance().TryReserve(MemoryCategory::WasmLinear, kSpuLocalStoreSize);
    local_store_.assign(kSpuLocalStoreSize, 0);
    bb_hits_.assign(kBasicBlockTableSize, 0u);
}

SpuInterpreter::~SpuInterpreter() {
    if (!local_store_.empty()) {
        MemoryBudget::Instance().Release(MemoryCategory::WasmLinear, local_store_.size());
    }
}

void SpuInterpreter::Reset() {
    state_ = SpuState{};
    std::memset(local_store_.data(), 0, local_store_.size());
    if (!bb_hits_.empty()) {
        std::memset(bb_hits_.data(), 0, bb_hits_.size() * sizeof(uint32_t));
    }
}

void SpuInterpreter::AttachMainMemory(uint8_t* ptr, uint32_t size) {
    main_mem_ = ptr;
    main_mem_size_ = size;
}

bool SpuInterpreter::LoadLocalStore(uint32_t ls_addr, const uint8_t* data, size_t size) {
    if (ls_addr + size > kSpuLocalStoreSize || ls_addr + size < ls_addr) return false;
    std::memcpy(local_store_.data() + ls_addr, data, size);
    return true;
}

bool SpuInterpreter::ReadLsBe32(uint32_t ls_addr, uint32_t& out) const {
    ls_addr &= (kSpuLsMask & ~3u);
    out = read_be32(local_store_.data() + ls_addr);
    return true;
}

bool SpuInterpreter::WriteLsBe32(uint32_t ls_addr, uint32_t value) {
    ls_addr &= (kSpuLsMask & ~3u);
    write_be32(local_store_.data() + ls_addr, value);
    return true;
}

bool SpuInterpreter::PushInMbox(uint32_t val) {
    if (state_.in_mbox_count >= kSpuInMboxDepth) return false;
    const uint32_t idx = (state_.in_mbox_head + state_.in_mbox_count) % kSpuInMboxDepth;
    state_.in_mbox[idx] = val;
    state_.in_mbox_count++;
    state_.event_status |= (1u << 4); // SPU_IN_MBOX_EVENT
    return true;
}

bool SpuInterpreter::PopOutMbox(uint32_t& out) {
    if (state_.out_mbox_count == 0) return false;
    out = state_.out_mbox;
    state_.out_mbox_count = 0;
    return true;
}

void SpuInterpreter::WriteSignal1(uint32_t val) {
    state_.sig_notify1 = state_.sig_notify1_or_mode ? (state_.sig_notify1 | val) : val;
    state_.sig_notify1_pending = true;
    state_.event_status |= (1u << 10);
}

void SpuInterpreter::WriteSignal2(uint32_t val) {
    state_.sig_notify2 = state_.sig_notify2_or_mode ? (state_.sig_notify2 | val) : val;
    state_.sig_notify2_pending = true;
    state_.event_status |= (1u << 9);
}

bool SpuInterpreter::ExecuteMfcListDma(const MfcCommand& cmd) {
    const bool is_get = (cmd.cmd == MFC_GETL_CMD || cmd.cmd == MFC_GETLB_CMD || cmd.cmd == MFC_GETLF_CMD);
    const bool is_put = (cmd.cmd == MFC_PUTL_CMD || cmd.cmd == MFC_PUTLB_CMD || cmd.cmd == MFC_PUTLF_CMD);
    if (!main_mem_ || (!is_get && !is_put) || cmd.size == 0 || (cmd.size % 8u) != 0) {
        state_.stop_reason = SpuStopReason::DmaFault;
        return false;
    }

    // List resides in Local Store at cmd.ea_low (8-byte big-endian entries: {u32 ltsize, u32 eal}).
    const uint32_t list_lsa = cmd.ea_low & kSpuLsMask;
    if (list_lsa + cmd.size > kSpuLocalStoreSize || list_lsa + cmd.size < list_lsa) {
        state_.stop_reason = SpuStopReason::DmaFault;
        return false;
    }

    uint32_t cur_lsa = cmd.lsa & kSpuLsMask;
    const uint32_t num_entries = cmd.size / 8u;
    for (uint32_t i = 0; i < num_entries; ++i) {
        const uint32_t entry_off = list_lsa + i * 8u;
        const uint32_t size_and_stall = read_be32(local_store_.data() + entry_off);
        const uint32_t eal = read_be32(local_store_.data() + entry_off + 4u);
        const uint32_t xfer_size = size_and_stall & 0x7FFFu; // bits 17..31 (max 16 KiB)
        if (xfer_size == 0 || xfer_size > 16384u) {
            state_.stop_reason = SpuStopReason::DmaFault;
            return false;
        }
        if (cur_lsa + xfer_size > kSpuLocalStoreSize || cur_lsa + xfer_size < cur_lsa) {
            state_.stop_reason = SpuStopReason::DmaFault;
            return false;
        }
        if (eal + xfer_size > main_mem_size_ || eal + xfer_size < eal) {
            state_.stop_reason = SpuStopReason::DmaFault;
            return false;
        }

        if (is_get) {
            std::memcpy(local_store_.data() + cur_lsa, main_mem_ + eal, xfer_size);
        } else {
            std::memcpy(main_mem_ + eal, local_store_.data() + cur_lsa, xfer_size);
        }
        if (size_and_stall & 0x80000000u) {
            state_.mfc_list_stall_stat |= (1u << (cmd.tag & 31u));
            state_.event_status |= 0x0002u; // MFC_LIST_STALL_NOTIFY_EVENT
        }
        // Per Cell BE spec, LSA advances by max(16, xfer_size) aligned to 16 bytes
        cur_lsa = (cur_lsa + ((xfer_size + 15u) & ~15u)) & kSpuLsMask;
        state_.dma_bytes_transferred += xfer_size;
        state_.dma_list_entries++;
    }

    state_.mfc_tag_status |= (1u << (cmd.tag & 31u));
    state_.dma_transfers++;
    return true;
}

bool SpuInterpreter::ExecuteMfcDma(const MfcCommand& cmd) {
    if (cmd.cmd == MFC_GETL_CMD || cmd.cmd == MFC_GETLB_CMD || cmd.cmd == MFC_GETLF_CMD ||
        cmd.cmd == MFC_PUTL_CMD || cmd.cmd == MFC_PUTLB_CMD || cmd.cmd == MFC_PUTLF_CMD) {
        return ExecuteMfcListDma(cmd);
    }

    if (cmd.cmd == MFC_GETLLAR_CMD || cmd.cmd == MFC_PUTLLC_CMD || cmd.cmd == MFC_PUTLLUC_CMD) {
        constexpr uint32_t kLineSize = 128u;
        if (!main_mem_ || (cmd.lsa & 0x7Fu) != 0 || (cmd.ea_low & 0x7Fu) != 0) {
            state_.stop_reason = SpuStopReason::DmaFault;
            return false;
        }
        const uint32_t lsa = cmd.lsa & kSpuLsMask;
        if (lsa + kLineSize > kSpuLocalStoreSize || cmd.ea_low + kLineSize > main_mem_size_ ||
            cmd.ea_low + kLineSize < cmd.ea_low) {
            state_.stop_reason = SpuStopReason::DmaFault;
            return false;
        }
        const uint32_t ea_line = cmd.ea_low;
        std::lock_guard<std::mutex> lock(g_spu_res_mu);
        state_.atomic_ops++;
        if (cmd.cmd == MFC_GETLLAR_CMD) {
            std::memcpy(local_store_.data() + lsa, main_mem_ + ea_line, kLineSize);
            g_spu_reservations[ea_line] = this;
            state_.mfc_atomic_status = MFC_GETLLAR_SUCCESS;
            state_.mfc_atomic_status_pending = true;
            state_.dma_bytes_transferred += kLineSize;
            state_.dma_transfers++;
            return true;
        }
        if (cmd.cmd == MFC_PUTLLUC_CMD) {
            std::memcpy(main_mem_ + ea_line, local_store_.data() + lsa, kLineSize);
            g_spu_reservations.erase(ea_line); // invalidate all reservations on this line
            state_.mfc_atomic_status = MFC_PUTLLUC_SUCCESS;
            state_.mfc_atomic_status_pending = true;
            state_.dma_bytes_transferred += kLineSize;
            state_.dma_transfers++;
            return true;
        }
        // MFC_PUTLLC_CMD: conditional store only if this SPU still holds the reservation
        auto it = g_spu_reservations.find(ea_line);
        if (it != g_spu_reservations.end() && it->second == this) {
            std::memcpy(main_mem_ + ea_line, local_store_.data() + lsa, kLineSize);
            g_spu_reservations.erase(it); // invalidate reservation on success
            state_.mfc_atomic_status = MFC_PUTLLC_SUCCESS;
            state_.mfc_atomic_status_pending = true;
            state_.dma_bytes_transferred += kLineSize;
            state_.dma_transfers++;
        } else {
            state_.mfc_atomic_status = MFC_PUTLLC_FAILURE;
            state_.mfc_atomic_status_pending = true;
            state_.atomic_failures++;
        }
        return true;
    }

    // Ordering/sync commands complete synchronously without touching memory.
    if (cmd.cmd == MFC_BARRIER_CMD || cmd.cmd == MFC_EIEIO_CMD || cmd.cmd == MFC_SYNC_CMD) {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        state_.mfc_tag_status |= (1u << (cmd.tag & 31u));
        return true;
    }

    if (!main_mem_ || cmd.size == 0) {
        state_.stop_reason = SpuStopReason::DmaFault;
        return false;
    }
    if ((cmd.lsa & kSpuLsMask) + cmd.size > kSpuLocalStoreSize) {
        state_.stop_reason = SpuStopReason::DmaFault;
        return false;
    }
    if (cmd.ea_low + cmd.size > main_mem_size_ || cmd.ea_low + cmd.size < cmd.ea_low) {
        state_.stop_reason = SpuStopReason::DmaFault;
        return false;
    }

    const uint32_t lsa = cmd.lsa & kSpuLsMask;
    if (cmd.cmd == MFC_GET_CMD || cmd.cmd == MFC_GETB_CMD || cmd.cmd == MFC_GETF_CMD || cmd.cmd == MFC_GETS_CMD) {
        if (cmd.cmd != MFC_GET_CMD) std::atomic_thread_fence(std::memory_order_acquire);
        std::memcpy(local_store_.data() + lsa, main_mem_ + cmd.ea_low, cmd.size);
    } else if (cmd.cmd == MFC_PUT_CMD || cmd.cmd == MFC_PUTB_CMD || cmd.cmd == MFC_PUTF_CMD ||
               cmd.cmd == MFC_PUTR_CMD || cmd.cmd == MFC_PUTRB_CMD || cmd.cmd == MFC_PUTRF_CMD ||
               cmd.cmd == MFC_PUTS_CMD || cmd.cmd == MFC_SNDSIG_CMD ||
               cmd.cmd == MFC_SNDSIGB_CMD || cmd.cmd == MFC_SNDSIGF_CMD) {
        std::memcpy(main_mem_ + cmd.ea_low, local_store_.data() + lsa, cmd.size);
        if (cmd.cmd != MFC_PUT_CMD) std::atomic_thread_fence(std::memory_order_release);
    } else {
        state_.stop_reason = SpuStopReason::DmaFault;
        return false;
    }

    state_.mfc_tag_status |= (1u << (cmd.tag & 31u));
    state_.dma_transfers++;
    state_.dma_bytes_transferred += cmd.size;
    return true;
}

bool SpuInterpreter::Step() {
    if (MemoryBudget::Instance().ShouldStopSafely()) {
        state_.stop_reason = SpuStopReason::BudgetStop;
        return false;
    }
    if (state_.stop_reason != SpuStopReason::None) {
        return false;
    }

    const uint32_t pc = state_.pc & (kSpuLsMask & ~3u);
    const uint32_t raw = read_be32(local_store_.data() + pc);
    state_.npc = (pc + 4u) & kSpuLsMask;

    const uint32_t rt = raw & 0x7Fu;
    const uint32_t ra = (raw >> 7) & 0x7Fu;
    const uint32_t rb = (raw >> 14) & 0x7Fu;
    const uint32_t rc_rrr = raw & 0x7Fu;
    const uint32_t rt_rrr = (raw >> 21) & 0x7Fu;

    const uint32_t op11 = (raw >> 21) & 0x7FFu;
    const uint32_t op10 = (raw >> 22) & 0x3FFu;
    const uint32_t op9  = (raw >> 23) & 0x1FFu;
    const uint32_t op8  = (raw >> 24) & 0xFFu;
    const uint32_t op7  = (raw >> 25) & 0x7Fu;
    const uint32_t op4  = (raw >> 28) & 0xFu;

    bool handled = true;

    // 4-bit opcode (RRR format, verified upstream SPUOpcodes.h): SELB, SHUFB, MPYA, FNMS, FMA, FMS
    if (op4 == 0xCu) { // MPYA rt, ra, rb, rc -> (int16)ra * (int16)rb + (int32)rc
        const auto& va = state_.gpr[ra];
        const auto& vb = state_.gpr[rb];
        const auto& vc = state_.gpr[rc_rrr];
        for (int i = 0; i < 4; ++i) {
            const int32_t a = static_cast<int16_t>(va.u32[i] & 0xFFFFu);
            const int32_t b = static_cast<int16_t>(vb.u32[i] & 0xFFFFu);
            state_.gpr[rt_rrr].u32[i] = static_cast<uint32_t>(a * b + static_cast<int32_t>(vc.u32[i]));
        }
    } else if (op4 == 0xDu) { // FNMS rt, ra, rb, rc -> rc - ra * rb
        const auto& va = state_.gpr[ra];
        const auto& vb = state_.gpr[rb];
        const auto& vc = state_.gpr[rc_rrr];
        for (int i = 0; i < 4; ++i) state_.gpr[rt_rrr].f32[i] = vc.f32[i] - (va.f32[i] * vb.f32[i]);
    } else if (op4 == 0xEu) { // FMA rt, ra, rb, rc -> ra * rb + rc
        spu_fma_f32(state_.gpr[rt_rrr], state_.gpr[ra], state_.gpr[rb], state_.gpr[rc_rrr]);
    } else if (op4 == 0xFu) { // FMS rt, ra, rb, rc -> ra * rb - rc
        const auto& va = state_.gpr[ra];
        const auto& vb = state_.gpr[rb];
        const auto& vc = state_.gpr[rc_rrr];
        for (int i = 0; i < 4; ++i) state_.gpr[rt_rrr].f32[i] = (va.f32[i] * vb.f32[i]) - vc.f32[i];
    } else if (op4 == 0x8u) { // SELB rt, ra, rb, rc -> (rc & rb) | (~rc & ra)
        const auto& va = state_.gpr[ra];
        const auto& vb = state_.gpr[rb];
        const auto& vc = state_.gpr[rc_rrr];
        for (int i = 0; i < 4; ++i) state_.gpr[rt_rrr].u32[i] = (vc.u32[i] & vb.u32[i]) | (~vc.u32[i] & va.u32[i]);
    } else if (op4 == 0xBu) { // SHUFB rt, ra, rb, rc (16-byte permute)
        const auto& va = state_.gpr[ra];
        const auto& vb = state_.gpr[rb];
        const auto& vc = state_.gpr[rc_rrr];
        V128 res;
        for (int i = 0; i < 16; ++i) {
            const uint8_t sel = vc.u8[i];
            if ((sel & 0xC0u) == 0xC0u) res.u8[i] = 0x80u;
            else if ((sel & 0xE0u) == 0xA0u) res.u8[i] = 0xFFu;
            else if ((sel & 0xE0u) == 0x80u) res.u8[i] = 0x00u;
            else if (sel & 0x10u) res.u8[i] = vb.u8[sel & 0x0Fu];
            else res.u8[i] = va.u8[sel & 0x0Fu];
        }
        state_.gpr[rt_rrr] = res;
    } else if (op7 == 0x08u || op7 == 0x09u) { // HBRA, HBRR (branch hint NOPs)
        // Architectural hint only; no state change in interpreter.
    } else if (op7 == 0x21u) { // ILA (18-bit unsigned)
        const uint32_t imm = (raw >> 7) & 0x3FFFFu;
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = imm;
    } else if (op10 == 0x1D8u) { // CFLTS rt, ra, i8
        const int scale_exp = 173 - static_cast<int>((raw >> 14) & 0xFFu);
        const double scale = std::ldexp(1.0, scale_exp);
        for (int i = 0; i < 4; ++i) {
            const double v = static_cast<double>(state_.gpr[ra].f32[i]) * scale;
            int32_t out = 0;
            if (std::isnan(v) || v <= -2147483648.0) out = std::isnan(v) ? 0 : INT32_MIN;
            else if (v >= 2147483647.0) out = INT32_MAX;
            else out = static_cast<int32_t>(v);
            state_.gpr[rt].u32[i] = static_cast<uint32_t>(out);
        }
    } else if (op10 == 0x1D9u) { // CFLTU rt, ra, i8
        const int scale_exp = 173 - static_cast<int>((raw >> 14) & 0xFFu);
        const double scale = std::ldexp(1.0, scale_exp);
        for (int i = 0; i < 4; ++i) {
            const double v = static_cast<double>(state_.gpr[ra].f32[i]) * scale;
            uint32_t out = 0;
            if (std::isnan(v) || v <= 0.0) out = 0u;
            else if (v >= 4294967295.0) out = UINT32_MAX;
            else out = static_cast<uint32_t>(v);
            state_.gpr[rt].u32[i] = out;
        }
    } else if (op10 == 0x1DAu) { // CSFLT rt, ra, i8
        const int scale_exp = static_cast<int>((raw >> 14) & 0xFFu) - 155;
        const double scale = std::ldexp(1.0, scale_exp);
        for (int i = 0; i < 4; ++i) {
            state_.gpr[rt].f32[i] = static_cast<float>(static_cast<double>(static_cast<int32_t>(state_.gpr[ra].u32[i])) * scale);
        }
    } else if (op10 == 0x1DBu) { // CUFLT rt, ra, i8
        const int scale_exp = static_cast<int>((raw >> 14) & 0xFFu) - 155;
        const double scale = std::ldexp(1.0, scale_exp);
        for (int i = 0; i < 4; ++i) {
            state_.gpr[rt].f32[i] = static_cast<float>(static_cast<double>(state_.gpr[ra].u32[i]) * scale);
        }
    } else if (op8 == 0x1Cu) { // AI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] + static_cast<uint32_t>(imm);
    } else if (op8 == 0x0Cu) { // SFI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = static_cast<uint32_t>(imm) - state_.gpr[ra].u32[i];
    } else if (op8 == 0x74u) { // MPYI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        for (int i = 0; i < 4; ++i) state_.gpr[rt].s32[i] = static_cast<int16_t>(state_.gpr[ra].u32[i]) * imm;
    } else if (op8 == 0x7Cu) { // CEQI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].s32[i] == imm) ? 0xFFFFFFFFu : 0u;
    } else if (op8 == 0x4Cu) { // CGTI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].s32[i] > imm) ? 0xFFFFFFFFu : 0u;
    } else if (op8 == 0x5Cu) { // CLGTI
        const uint32_t imm = static_cast<uint32_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].u32[i] > imm) ? 0xFFFFFFFFu : 0u;
    } else if (op8 == 0x4Du) { // CGTHI
        const int16_t imm = static_cast<int16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = (static_cast<int16_t>(state_.gpr[ra].u16[i]) > imm) ? 0xFFFFu : 0u;
    } else if (op8 == 0x4Eu) { // CGTBI
        const int8_t imm = static_cast<int8_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 16; ++i) state_.gpr[rt].u8[i] = (static_cast<int8_t>(state_.gpr[ra].u8[i]) > imm) ? 0xFFu : 0u;
    } else if (op8 == 0x4Fu) { // HGTI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        if (static_cast<int32_t>(state_.gpr[ra].u32[0]) > imm) {
            state_.stop_reason = SpuStopReason::StopSignal;
            state_.stop_code = 0x3FFF;
            return false;
        }
    } else if (op8 == 0x5Du) { // CLGTHI
        const uint16_t imm = static_cast<uint16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = (state_.gpr[ra].u16[i] > imm) ? 0xFFFFu : 0u;
    } else if (op8 == 0x5Eu) { // CLGTBI
        const uint8_t imm = static_cast<uint8_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 16; ++i) state_.gpr[rt].u8[i] = (state_.gpr[ra].u8[i] > imm) ? 0xFFu : 0u;
    } else if (op8 == 0x5Fu) { // HLGTI
        const uint32_t imm = static_cast<uint32_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        if (state_.gpr[ra].u32[0] > imm) {
            state_.stop_reason = SpuStopReason::StopSignal;
            state_.stop_code = 0x3FFF;
            return false;
        }
    } else if (op8 == 0x7Du) { // CEQHI
        const int16_t imm = static_cast<int16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = (static_cast<int16_t>(state_.gpr[ra].u16[i]) == imm) ? 0xFFFFu : 0u;
    } else if (op8 == 0x7Eu) { // CEQBI
        const int8_t imm = static_cast<int8_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 16; ++i) state_.gpr[rt].u8[i] = (static_cast<int8_t>(state_.gpr[ra].u8[i]) == imm) ? 0xFFu : 0u;
    } else if (op8 == 0x7Fu) { // HEQI
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10);
        if (static_cast<int32_t>(state_.gpr[ra].u32[0]) == imm) {
            state_.stop_reason = SpuStopReason::StopSignal;
            state_.stop_code = 0x3FFF;
            return false;
        }
    } else if (op8 == 0x04u) { // ORI
        const uint32_t imm = static_cast<uint32_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] | imm;
    } else if (op8 == 0x05u) { // ORHI
        const uint16_t imm = static_cast<uint16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = static_cast<uint16_t>(state_.gpr[ra].u16[i] | imm);
    } else if (op8 == 0x06u) { // ORBI
        const uint8_t imm = static_cast<uint8_t>((raw >> 14) & 0xFFu);
        for (int i = 0; i < 16; ++i) state_.gpr[rt].u8[i] = static_cast<uint8_t>(state_.gpr[ra].u8[i] | imm);
    } else if (op8 == 0x0Du) { // SFHI
        const uint16_t imm = static_cast<uint16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = static_cast<uint16_t>(imm - state_.gpr[ra].u16[i]);
    } else if (op8 == 0x14u) { // ANDI
        const uint32_t imm = static_cast<uint32_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] & imm;
    } else if (op8 == 0x15u) { // ANDHI
        const uint16_t imm = static_cast<uint16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = static_cast<uint16_t>(state_.gpr[ra].u16[i] & imm);
    } else if (op8 == 0x16u) { // ANDBI
        const uint8_t imm = static_cast<uint8_t>((raw >> 14) & 0xFFu);
        for (int i = 0; i < 16; ++i) state_.gpr[rt].u8[i] = static_cast<uint8_t>(state_.gpr[ra].u8[i] & imm);
    } else if (op8 == 0x1Du) { // AHI
        const uint16_t imm = static_cast<uint16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = static_cast<uint16_t>(state_.gpr[ra].u16[i] + imm);
    } else if (op8 == 0x44u) { // XORI
        const uint32_t imm = static_cast<uint32_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] ^ imm;
    } else if (op8 == 0x45u) { // XORHI
        const uint16_t imm = static_cast<uint16_t>(sign_extend((raw >> 14) & 0x3FFu, 10));
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = static_cast<uint16_t>(state_.gpr[ra].u16[i] ^ imm);
    } else if (op8 == 0x46u) { // XORBI
        const uint8_t imm = static_cast<uint8_t>((raw >> 14) & 0xFFu);
        for (int i = 0; i < 16; ++i) state_.gpr[rt].u8[i] = static_cast<uint8_t>(state_.gpr[ra].u8[i] ^ imm);
    } else if (op8 == 0x34u) { // LQD
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10) << 4;
        const uint32_t addr = (state_.gpr[ra].u32[0] + static_cast<uint32_t>(imm)) & (kSpuLsMask & ~0xFu);
        spu_read_v128_be(local_store_.data(), addr, state_.gpr[rt]);
    } else if (op8 == 0x24u) { // STQD
        const int32_t imm = sign_extend((raw >> 14) & 0x3FFu, 10) << 4;
        const uint32_t addr = (state_.gpr[ra].u32[0] + static_cast<uint32_t>(imm)) & (kSpuLsMask & ~0xFu);
        spu_write_v128_be(local_store_.data(), addr, state_.gpr[rt]);
    } else if (op8 == 0x75u) { // MPYUI rt, ra, i10 (unsigned 16x16->32)
        const uint32_t imm = static_cast<uint32_t>(sign_extend((raw >> 14) & 0x3FFu, 10)) & 0xFFFFu;
        for (int i = 0; i < 4; ++i) {
            state_.gpr[rt].u32[i] = (state_.gpr[ra].u32[i] & 0xFFFFu) * imm;
        }
    } else if (op9 == 0x41u) { // STQA rt, i16
        const uint32_t addr = (((raw >> 7) & 0xFFFFu) << 2) & (kSpuLsMask & ~0xFu);
        spu_write_v128_be(local_store_.data(), addr, state_.gpr[rt]);
    } else if (op9 == 0x44u) { // BRHZ rt, i16
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        if (state_.gpr[rt].u16[1] == 0u) state_.npc = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~3u);
    } else if (op9 == 0x46u) { // BRHNZ rt, i16
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        if (state_.gpr[rt].u16[1] != 0u) state_.npc = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~3u);
    } else if (op9 == 0x47u) { // STQR rt, i16
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        const uint32_t addr = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~0xFu);
        spu_write_v128_be(local_store_.data(), addr, state_.gpr[rt]);
    } else if (op9 == 0x61u) { // LQA rt, i16
        const uint32_t addr = (((raw >> 7) & 0xFFFFu) << 2) & (kSpuLsMask & ~0xFu);
        spu_read_v128_be(local_store_.data(), addr, state_.gpr[rt]);
    } else if (op9 == 0x62u) { // BRASL rt, i16
        const uint32_t target = (((raw >> 7) & 0xFFFFu) << 2) & (kSpuLsMask & ~3u);
        state_.gpr[rt].u32[0] = (pc + 4u) & kSpuLsMask;
        state_.gpr[rt].u32[1] = 0u;
        state_.gpr[rt].u32[2] = 0u;
        state_.gpr[rt].u32[3] = 0u;
        state_.npc = target;
    } else if (op9 == 0x65u) { // FSMBI rt, i16 (Form Select Mask for Bytes Immediate)
        const uint32_t mask = (raw >> 7) & 0xFFFFu;
        for (int i = 0; i < 16; ++i) {
            state_.gpr[rt].u8[15 - i] = ((mask >> i) & 1u) ? 0xFFu : 0x00u;
        }
    } else if (op9 == 0x67u) { // LQR rt, i16
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        const uint32_t addr = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~0xFu);
        spu_read_v128_be(local_store_.data(), addr, state_.gpr[rt]);
    } else if (op9 == 0x81u) { // IL (16-bit sign-extended)
        const int32_t imm = sign_extend((raw >> 7) & 0xFFFFu, 16);
        for (int i = 0; i < 4; ++i) state_.gpr[rt].s32[i] = imm;
    } else if (op9 == 0x82u) { // ILHU
        const uint32_t imm = ((raw >> 7) & 0xFFFFu) << 16;
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = imm;
    } else if (op9 == 0x83u) { // ILH (16-bit immediate splatted to all 8 halfwords)
        const uint16_t imm = static_cast<uint16_t>((raw >> 7) & 0xFFFFu);
        for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = imm;
    } else if (op9 == 0xC1u) { // IOHL
        const uint32_t imm = (raw >> 7) & 0xFFFFu;
        for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] |= imm;
    } else if (op9 == 0x64u) { // BR
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        state_.npc = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~3u);
    } else if (op9 == 0x60u) { // BRA
        const uint32_t target = ((raw >> 7) & 0xFFFFu) << 2;
        state_.npc = target & (kSpuLsMask & ~3u);
    } else if (op9 == 0x66u) { // BRSL
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        state_.gpr[rt].u32[0] = (pc + 4u) & kSpuLsMask;
        state_.npc = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~3u);
    } else if (op9 == 0x42u) { // BRNZ
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        if (state_.gpr[rt].u32[0] != 0) state_.npc = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~3u);
    } else if (op9 == 0x40u) { // BRZ
        const int32_t disp = sign_extend((raw >> 7) & 0xFFFFu, 16) << 2;
        if (state_.gpr[rt].u32[0] == 0) state_.npc = (pc + static_cast<uint32_t>(disp)) & (kSpuLsMask & ~3u);
    } else {
        switch (op11) {
            case 0x000u: // STOP
                state_.stop_code = raw & 0x3FFFu;
                state_.stop_reason = SpuStopReason::StopSignal;
                handled = false;
                break;
            case 0x001u: // LNOP
            case 0x201u: // NOP
                break;
            case 0x0C0u: spu_add_u32(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]); break; // A
            case 0x040u: spu_sub_u32(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]); break; // SF
            case 0x0C1u: spu_and(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]);     break; // AND
            case 0x041u: spu_or(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]);      break; // OR
            case 0x241u: spu_xor(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]);     break; // XOR
            case 0x2C1u: { // ANDC
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] & ~state_.gpr[rb].u32[i];
                break;
            }
            case 0x2C9u: { // ORC (verified upstream SPUOpcodes.h: 0x2C9, was 0x249)
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] | ~state_.gpr[rb].u32[i];
                break;
            }
            case 0x0C9u: { // NAND
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = ~(state_.gpr[ra].u32[i] & state_.gpr[rb].u32[i]);
                break;
            }
            case 0x049u: { // NOR
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = ~(state_.gpr[ra].u32[i] | state_.gpr[rb].u32[i]);
                break;
            }
            case 0x249u: { // EQV (verified upstream SPUOpcodes.h: 0x249, was 0x248)
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = ~(state_.gpr[ra].u32[i] ^ state_.gpr[rb].u32[i]);
                break;
            }
            case 0x248u: { // CGTH (compare greater than signed halfword)
                for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = (static_cast<int16_t>(state_.gpr[ra].u16[i]) > static_cast<int16_t>(state_.gpr[rb].u16[i])) ? 0xFFFFu : 0u;
                break;
            }
            case 0x2C8u: { // CLGTH (compare logical greater than unsigned halfword)
                for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = (state_.gpr[ra].u16[i] > state_.gpr[rb].u16[i]) ? 0xFFFFu : 0u;
                break;
            }
            case 0x3C8u: { // CEQH (compare equal halfword)
                for (int i = 0; i < 8; ++i) state_.gpr[rt].u16[i] = (state_.gpr[ra].u16[i] == state_.gpr[rb].u16[i]) ? 0xFFFFu : 0u;
                break;
            }
            case 0x1B0u: { // GB (gather bits from words)
                uint32_t mask = 0u;
                for (int i = 0; i < 4; ++i) mask |= (state_.gpr[ra].u32[i] & 1u) << i;
                state_.gpr[rt].u32[0] = mask;
                state_.gpr[rt].u32[1] = 0u;
                state_.gpr[rt].u32[2] = 0u;
                state_.gpr[rt].u32[3] = 0u;
                break;
            }
            case 0x2A5u: { // CLZ
                for (int i = 0; i < 4; ++i) {
                    const uint32_t v = state_.gpr[ra].u32[i];
                    state_.gpr[rt].u32[i] = v ? static_cast<uint32_t>(__builtin_clz(v)) : 32u;
                }
                break;
            }
            case 0x05Bu: { // SHL
                for (int i = 0; i < 4; ++i) {
                    const uint32_t sh = state_.gpr[rb].u32[i] & 0x3Fu;
                    state_.gpr[rt].u32[i] = (sh >= 32u) ? 0u : (state_.gpr[ra].u32[i] << sh);
                }
                break;
            }
            case 0x07Bu: { // SHLI
                const uint32_t sh = rb & 0x3Fu;
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = (sh >= 32u) ? 0u : (state_.gpr[ra].u32[i] << sh);
                }
                break;
            }
            case 0x058u: { // ROT
                for (int i = 0; i < 4; ++i) {
                    const uint32_t sh = state_.gpr[rb].u32[i] & 31u;
                    const uint32_t v = state_.gpr[ra].u32[i];
                    state_.gpr[rt].u32[i] = sh ? ((v << sh) | (v >> (32u - sh))) : v;
                }
                break;
            }
            case 0x078u: { // ROTI
                const uint32_t sh = rb & 31u;
                for (int i = 0; i < 4; ++i) {
                    const uint32_t v = state_.gpr[ra].u32[i];
                    state_.gpr[rt].u32[i] = sh ? ((v << sh) | (v >> (32u - sh))) : v;
                }
                break;
            }
            case 0x059u: { // ROTM (logical shift right by negated count)
                for (int i = 0; i < 4; ++i) {
                    const uint32_t sh = (0u - state_.gpr[rb].u32[i]) & 0x3Fu;
                    state_.gpr[rt].u32[i] = (sh >= 32u) ? 0u : (state_.gpr[ra].u32[i] >> sh);
                }
                break;
            }
            case 0x079u: { // ROTMI
                const uint32_t sh = (0u - sign_extend(rb, 7)) & 0x3Fu;
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = (sh >= 32u) ? 0u : (state_.gpr[ra].u32[i] >> sh);
                }
                break;
            }
            case 0x1DFu: { // SHLQBY
                const uint32_t sh = state_.gpr[rb].u32[0] & 0x1Fu;
                V128 res;
                if (sh < 16u) {
                    for (uint32_t i = 0; i < 16u - sh; ++i) res.u8[i] = state_.gpr[ra].u8[i + sh];
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1FFu: { // SHLQBYI
                const uint32_t sh = rb & 0x1Fu;
                V128 res;
                if (sh < 16u) {
                    for (uint32_t i = 0; i < 16u - sh; ++i) res.u8[i] = state_.gpr[ra].u8[i + sh];
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1DCu: { // ROTQBY
                const uint32_t sh = state_.gpr[rb].u32[0] & 0x0Fu;
                V128 res;
                for (uint32_t i = 0; i < 16u; ++i) res.u8[i] = state_.gpr[ra].u8[(i + sh) & 0x0Fu];
                state_.gpr[rt] = res;
                break;
            }
            case 0x1FCu: { // ROTQBYI
                const uint32_t sh = rb & 0x0Fu;
                V128 res;
                for (uint32_t i = 0; i < 16u; ++i) res.u8[i] = state_.gpr[ra].u8[(i + sh) & 0x0Fu];
                state_.gpr[rt] = res;
                break;
            }
            case 0x3C0u: { // CEQ
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].u32[i] == state_.gpr[rb].u32[i]) ? 0xFFFFFFFFu : 0u;
                break;
            }
            case 0x240u: { // CGT
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].s32[i] > state_.gpr[rb].s32[i]) ? 0xFFFFFFFFu : 0u;
                break;
            }
            case 0x2C0u: { // CLGT
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].u32[i] > state_.gpr[rb].u32[i]) ? 0xFFFFFFFFu : 0u;
                break;
            }
            case 0x3C2u: { // FCEQ
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].f32[i] == state_.gpr[rb].f32[i]) ? 0xFFFFFFFFu : 0u;
                break;
            }
            case 0x2C2u: { // FCGT
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].f32[i] > state_.gpr[rb].f32[i]) ? 0xFFFFFFFFu : 0u;
                break;
            }
            case 0x3C4u: { // MPY
                for (int i = 0; i < 4; ++i) state_.gpr[rt].s32[i] = static_cast<int16_t>(state_.gpr[ra].u32[i]) * static_cast<int16_t>(state_.gpr[rb].u32[i]);
                break;
            }
            case 0x3CCu: { // MPYU
                for (int i = 0; i < 4; ++i) state_.gpr[rt].u32[i] = (state_.gpr[ra].u32[i] & 0xFFFFu) * (state_.gpr[rb].u32[i] & 0xFFFFu);
                break;
            }
            case 0x3C5u: { // MPYH
                for (int i = 0; i < 4; ++i) {
                    const int32_t hi = static_cast<int16_t>(state_.gpr[ra].u32[i] >> 16);
                    const int32_t lo = static_cast<int16_t>(state_.gpr[rb].u32[i] & 0xFFFFu);
                    state_.gpr[rt].s32[i] = (hi * lo) << 16;
                }
                break;
            }
            case 0x1B8u: { // FREST
                for (int i = 0; i < 4; ++i) state_.gpr[rt].f32[i] = 1.0f / state_.gpr[ra].f32[i];
                break;
            }
            case 0x1B9u: { // FRSQEST
                for (int i = 0; i < 4; ++i) state_.gpr[rt].f32[i] = 1.0f / __builtin_sqrtf(state_.gpr[ra].f32[i] < 0.0f ? -state_.gpr[ra].f32[i] : state_.gpr[ra].f32[i]);
                break;
            }
            case 0x053u: { // ABSDB (byte absolute difference)
                for (int i = 0; i < 16; ++i) {
                    const int a = state_.gpr[ra].u8[i];
                    const int b = state_.gpr[rb].u8[i];
                    state_.gpr[rt].u8[i] = static_cast<uint8_t>(a > b ? (a - b) : (b - a));
                }
                break;
            }
            case 0x0D3u: { // AVGB (average bytes)
                for (int i = 0; i < 16; ++i) {
                    state_.gpr[rt].u8[i] = static_cast<uint8_t>((static_cast<uint32_t>(state_.gpr[ra].u8[i]) + static_cast<uint32_t>(state_.gpr[rb].u8[i]) + 1u) >> 1);
                }
                break;
            }
            case 0x1B1u: { // GBH (gather bits from halfwords)
                uint32_t res = 0;
                for (int i = 0; i < 8; ++i) res |= ((state_.gpr[ra].u16[i] & 1u) << i);
                state_.gpr[rt] = V128{};
                state_.gpr[rt].u32[0] = res;
                break;
            }
            case 0x1B2u: { // GBB (gather bits from bytes)
                uint32_t res = 0;
                for (int i = 0; i < 16; ++i) res |= ((state_.gpr[ra].u8[i] & 1u) << i);
                state_.gpr[rt] = V128{};
                state_.gpr[rt].u32[0] = res;
                break;
            }
            case 0x048u: { // SFH (subtract from halfword)
                for (int i = 0; i < 8; ++i) {
                    state_.gpr[rt].u16[i] = static_cast<uint16_t>(state_.gpr[rb].u16[i] - state_.gpr[ra].u16[i]);
                }
                break;
            }
            case 0x0C8u: { // AH (add halfword)
                for (int i = 0; i < 8; ++i) {
                    state_.gpr[rt].u16[i] = static_cast<uint16_t>(state_.gpr[ra].u16[i] + state_.gpr[rb].u16[i]);
                }
                break;
            }
            case 0x042u: { // BG (borrow generate)
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = (state_.gpr[rb].u32[i] >= state_.gpr[ra].u32[i]) ? 1u : 0u;
                }
                break;
            }
            case 0x0C2u: { // CG (carry generate)
                for (int i = 0; i < 4; ++i) {
                    const uint64_t sum = static_cast<uint64_t>(state_.gpr[ra].u32[i]) +
                                         static_cast<uint64_t>(state_.gpr[rb].u32[i]);
                    state_.gpr[rt].u32[i] = static_cast<uint32_t>(sum >> 32);
                }
                break;
            }
            case 0x340u: { // ADDX (add extended)
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = state_.gpr[ra].u32[i] + state_.gpr[rb].u32[i] + (state_.gpr[rt].u32[i] & 1u);
                }
                break;
            }
            case 0x341u: { // SFX (subtract from extended)
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = state_.gpr[rb].u32[i] + ~state_.gpr[ra].u32[i] + (state_.gpr[rt].u32[i] & 1u);
                }
                break;
            }
            case 0x1B4u: { // FSM (form select mask for words)
                const uint32_t mask = state_.gpr[ra].u32[0] & 0xFu;
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = ((mask >> i) & 1u) ? 0xFFFFFFFFu : 0x00000000u;
                }
                break;
            }
            case 0x1B5u: { // FSMH (form select mask for halfwords)
                const uint32_t mask = state_.gpr[ra].u32[0] & 0xFFu;
                for (int i = 0; i < 8; ++i) {
                    state_.gpr[rt].u16[i] = ((mask >> i) & 1u) ? 0xFFFFu : 0x0000u;
                }
                break;
            }
            case 0x1B6u: { // FSMB (form select mask for bytes)
                const uint32_t mask = state_.gpr[ra].u32[0] & 0xFFFFu;
                for (int i = 0; i < 16; ++i) {
                    state_.gpr[rt].u8[i] = ((mask >> i) & 1u) ? 0xFFu : 0x00u;
                }
                break;
            }
            case 0x1DDu: { // ROTQMBY (rotate quadword & mask by bytes)
                const uint32_t s = (0u - state_.gpr[rb].u32[0]) & 0x1Fu;
                const V128 a = state_.gpr[ra];
                V128 res{};
                for (uint32_t i = 0; i < 16; ++i) {
                    res.u8[i] = (i + s < 16u) ? a.u8[i + s] : 0u;
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1F9u: { // ROTQMBII (rotate quadword & mask by bits immediate)
                const uint32_t s = (0u - rb) & 0x7u;
                const V128 a = state_.gpr[ra];
                V128 res{};
                if (s == 0) {
                    res = a;
                } else {
                    for (int i = 0; i < 16; ++i) {
                        const uint8_t cur = a.u8[i] >> s;
                        const uint8_t nxt = (i + 1 < 16) ? static_cast<uint8_t>(a.u8[i + 1] << (8u - s)) : 0u;
                        res.u8[i] = static_cast<uint8_t>(cur | nxt);
                    }
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1FBu: { // SHLQBII (shift left quadword by bits immediate)
                const uint32_t s = rb & 0x7u;
                const V128 a = state_.gpr[ra];
                V128 res{};
                if (s == 0) {
                    res = a;
                } else {
                    for (int i = 0; i < 16; ++i) {
                        const uint8_t cur = static_cast<uint8_t>(a.u8[i] << s);
                        const uint8_t prv = (i > 0) ? static_cast<uint8_t>(a.u8[i - 1] >> (8u - s)) : 0u;
                        res.u8[i] = static_cast<uint8_t>(cur | prv);
                    }
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1CCu: { // ROTQBYBI (rotate quadword by bytes from bit shift count)
                const uint32_t s = (state_.gpr[rb].u32[0] >> 3) & 0xFu;
                const V128 a = state_.gpr[ra];
                V128 res{};
                for (uint32_t i = 0; i < 16; ++i) {
                    res.u8[i] = a.u8[(i - s) & 0xFu];
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1CDu: { // ROTQMBYBI (rotate quadword & mask by bytes from bit shift count)
                const uint32_t s = (0u - (state_.gpr[rb].u32[0] >> 3)) & 0x1Fu;
                const V128 a = state_.gpr[ra];
                V128 res{};
                for (uint32_t i = 0; i < 16; ++i) {
                    res.u8[i] = (i + s < 16u) ? a.u8[i + s] : 0u;
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1CFu: { // SHLQBYBI (shift left quadword by bytes from bit shift count)
                const uint32_t s = (state_.gpr[rb].u32[0] >> 3) & 0x1Fu;
                const V128 a = state_.gpr[ra];
                V128 res{};
                for (uint32_t i = 0; i < 16; ++i) {
                    res.u8[i] = (i >= s) ? a.u8[i - s] : 0u;
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1D8u: { // ROTQBI (rotate quadword by bits)
                const uint32_t s = state_.gpr[rb].u32[0] & 0x7u;
                const V128 a = state_.gpr[ra];
                V128 res{};
                if (s == 0) {
                    res = a;
                } else {
                    for (uint32_t i = 0; i < 16; ++i) {
                        const uint8_t cur = static_cast<uint8_t>(a.u8[i] << s);
                        const uint8_t prv = static_cast<uint8_t>(a.u8[(i - 1u) & 0xFu] >> (8u - s));
                        res.u8[i] = static_cast<uint8_t>(cur | prv);
                    }
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1DBu: { // SHLQBI (shift left quadword by bits)
                const uint32_t s = state_.gpr[rb].u32[0] & 0x7u;
                const V128 a = state_.gpr[ra];
                V128 res{};
                if (s == 0) {
                    res = a;
                } else {
                    for (int i = 0; i < 16; ++i) {
                        const uint8_t cur = static_cast<uint8_t>(a.u8[i] << s);
                        const uint8_t prv = (i > 0) ? static_cast<uint8_t>(a.u8[i - 1] >> (8u - s)) : 0u;
                        res.u8[i] = static_cast<uint8_t>(cur | prv);
                    }
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1F8u: { // ROTQBII (rotate quadword by bits immediate)
                const uint32_t s = rb & 0x7u;
                const V128 a = state_.gpr[ra];
                V128 res{};
                if (s == 0) {
                    res = a;
                } else {
                    for (uint32_t i = 0; i < 16; ++i) {
                        const uint8_t cur = static_cast<uint8_t>(a.u8[i] << s);
                        const uint8_t prv = static_cast<uint8_t>(a.u8[(i - 1u) & 0xFu] >> (8u - s));
                        res.u8[i] = static_cast<uint8_t>(cur | prv);
                    }
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x1F0u: { // ORX (or across words)
                const uint32_t ored = state_.gpr[ra].u32[0] | state_.gpr[ra].u32[1] |
                                      state_.gpr[ra].u32[2] | state_.gpr[ra].u32[3];
                state_.gpr[rt] = V128{};
                state_.gpr[rt].u32[0] = ored;
                break;
            }
            case 0x2A6u: { // XSWD (extend sign word to doubleword)
                const int64_t lo = static_cast<int64_t>(static_cast<int32_t>(state_.gpr[ra].u32[0]));
                const int64_t hi = static_cast<int64_t>(static_cast<int32_t>(state_.gpr[ra].u32[2]));
                state_.gpr[rt].u64[0] = static_cast<uint64_t>(lo);
                state_.gpr[rt].u64[1] = static_cast<uint64_t>(hi);
                break;
            }
            case 0x2AEu: { // XSHW (extend sign halfword to word)
                for (int i = 0; i < 4; ++i) {
                    state_.gpr[rt].u32[i] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(state_.gpr[ra].u32[i] & 0xFFFFu)));
                }
                break;
            }
            case 0x2B6u: { // XSBH (extend sign byte to halfword)
                for (int i = 0; i < 8; ++i) {
                    state_.gpr[rt].u16[i] = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(state_.gpr[ra].u16[i] & 0xFFu)));
                }
                break;
            }
            case 0x1D4u: // CBX
            case 0x1D5u: // CHX
            case 0x1D6u: // CWX
            case 0x1D7u: // CDX
            case 0x1F4u: // CBD
            case 0x1F5u: // CHD
            case 0x1F6u: // CWD
            case 0x1F7u: { // CDD
                const bool is_imm = (op11 >= 0x1F4u);
                const uint32_t offs = is_imm ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>((rb << 1))) >> 1)
                                             : state_.gpr[rb].u32[0];
                const uint32_t addr = state_.gpr[ra].u32[0] + offs;
                V128 res{};
                res.u64[0] = 0x18191A1B1C1D1E1Full;
                res.u64[1] = 0x1011121314151617ull;
                switch (op11 & 3u) {
                    case 0u: res.u8[~addr & 0xFu] = 0x03u; break;
                    case 1u: res.u16[(~addr & 0xEu) >> 1] = 0x0203u; break;
                    case 2u: res.u32[(~addr & 0xCu) >> 2] = 0x00010203u; break;
                    case 3u: res.u64[(~addr & 0x8u) >> 3] = 0x0001020304050607ull; break;
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x002u: // SYNC (synchronize)
            case 0x003u: // DSYNC (data synchronize)
            case 0x1ACu: // HBR (hint for branch)
                break;
            case 0x1D9u: { // ROTQMBI (rotate quadword & mask by bits)
                const uint32_t s = (0u - state_.gpr[rb].u32[0]) & 0x7u;
                const V128 a = state_.gpr[ra];
                V128 res{};
                if (s == 0) {
                    res = a;
                } else {
                    for (int i = 0; i < 16; ++i) {
                        const uint8_t cur = a.u8[i] >> s;
                        const uint8_t nxt = (i + 1 < 16) ? static_cast<uint8_t>(a.u8[i + 1] << (8u - s)) : 0u;
                        res.u8[i] = static_cast<uint8_t>(cur | nxt);
                    }
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x258u: { // HGT (halt if greater than signed)
                if (static_cast<int32_t>(state_.gpr[ra].u32[0]) > static_cast<int32_t>(state_.gpr[rb].u32[0])) {
                    state_.stop_reason = SpuStopReason::StopSignal;
                    state_.stop_code = 0x3FFF;
                    return false;
                }
                break;
            }
            case 0x2D8u: { // HLGT (halt if logically greater than)
                if (state_.gpr[ra].u32[0] > state_.gpr[rb].u32[0]) {
                    state_.stop_reason = SpuStopReason::StopSignal;
                    state_.stop_code = 0x3FFF;
                    return false;
                }
                break;
            }
            case 0x3D8u: { // HEQ (halt if equal)
                if (state_.gpr[ra].u32[0] == state_.gpr[rb].u32[0]) {
                    state_.stop_reason = SpuStopReason::StopSignal;
                    state_.stop_code = 0x3FFF;
                    return false;
                }
                break;
            }
            case 0x05Au: { // ROTMA (rotate and mask algebraic word)
                for (int i = 0; i < 4; ++i) {
                    const uint32_t sh = (0u - state_.gpr[rb].u32[i]) & 0x3Fu;
                    const int32_t v = static_cast<int32_t>(state_.gpr[ra].u32[i]);
                    state_.gpr[rt].u32[i] = static_cast<uint32_t>(v >> (sh >= 32u ? 31u : sh));
                }
                break;
            }
            case 0x07Au: { // ROTMAI (rotate and mask algebraic word immediate)
                const uint32_t sh = (0u - static_cast<uint32_t>(sign_extend(rb, 7))) & 0x3Fu;
                for (int i = 0; i < 4; ++i) {
                    const int32_t v = static_cast<int32_t>(state_.gpr[ra].u32[i]);
                    state_.gpr[rt].u32[i] = static_cast<uint32_t>(v >> (sh >= 32u ? 31u : sh));
                }
                break;
            }
            case 0x05Cu: { // ROTH (rotate halfword)
                for (int i = 0; i < 8; ++i) {
                    const uint32_t sh = state_.gpr[rb].u16[i] & 0xFu;
                    const uint16_t v = state_.gpr[ra].u16[i];
                    state_.gpr[rt].u16[i] = sh ? static_cast<uint16_t>((v << sh) | (v >> (16u - sh))) : v;
                }
                break;
            }
            case 0x07Cu: { // ROTHI (rotate halfword immediate)
                const uint32_t sh = rb & 0xFu;
                for (int i = 0; i < 8; ++i) {
                    const uint16_t v = state_.gpr[ra].u16[i];
                    state_.gpr[rt].u16[i] = sh ? static_cast<uint16_t>((v << sh) | (v >> (16u - sh))) : v;
                }
                break;
            }
            case 0x05Du: { // ROTHM (rotate and mask halfword)
                for (int i = 0; i < 8; ++i) {
                    const uint32_t sh = (0u - static_cast<uint32_t>(state_.gpr[rb].u16[i])) & 0x1Fu;
                    state_.gpr[rt].u16[i] = (sh >= 16u) ? 0u : static_cast<uint16_t>(state_.gpr[ra].u16[i] >> sh);
                }
                break;
            }
            case 0x07Du: { // ROTHMI (rotate and mask halfword immediate)
                const uint32_t sh = (0u - static_cast<uint32_t>(sign_extend(rb, 7))) & 0x1Fu;
                for (int i = 0; i < 8; ++i) {
                    state_.gpr[rt].u16[i] = (sh >= 16u) ? 0u : static_cast<uint16_t>(state_.gpr[ra].u16[i] >> sh);
                }
                break;
            }
            case 0x05Eu: { // ROTMAH (rotate and mask algebraic halfword)
                for (int i = 0; i < 8; ++i) {
                    const uint32_t sh = (0u - static_cast<uint32_t>(state_.gpr[rb].u16[i])) & 0x1Fu;
                    const int16_t v = static_cast<int16_t>(state_.gpr[ra].u16[i]);
                    state_.gpr[rt].u16[i] = static_cast<uint16_t>(v >> (sh >= 16u ? 15u : sh));
                }
                break;
            }
            case 0x07Eu: { // ROTMAHI (rotate and mask algebraic halfword immediate)
                const uint32_t sh = (0u - static_cast<uint32_t>(sign_extend(rb, 7))) & 0x1Fu;
                for (int i = 0; i < 8; ++i) {
                    const int16_t v = static_cast<int16_t>(state_.gpr[ra].u16[i]);
                    state_.gpr[rt].u16[i] = static_cast<uint16_t>(v >> (sh >= 16u ? 15u : sh));
                }
                break;
            }
            case 0x05Fu: { // SHLH (shift left halfword)
                for (int i = 0; i < 8; ++i) {
                    const uint32_t sh = state_.gpr[rb].u16[i] & 0x1Fu;
                    state_.gpr[rt].u16[i] = (sh >= 16u) ? 0u : static_cast<uint16_t>(state_.gpr[ra].u16[i] << sh);
                }
                break;
            }
            case 0x07Fu: { // SHLHI (shift left halfword immediate)
                const uint32_t sh = rb & 0x1Fu;
                for (int i = 0; i < 8; ++i) {
                    state_.gpr[rt].u16[i] = (sh >= 16u) ? 0u : static_cast<uint16_t>(state_.gpr[ra].u16[i] << sh);
                }
                break;
            }
            case 0x140u: { // STOPD (stop and signal with dependencies)
                state_.stop_reason = SpuStopReason::StopSignal;
                state_.stop_code = 0x3FFF;
                return false;
            }
            case 0x253u: { // SUMB (sum bytes into halfwords)
                const V128 a = state_.gpr[ra];
                const V128 b = state_.gpr[rb];
                for (int i = 0; i < 4; ++i) {
                    const uint16_t sb = static_cast<uint16_t>(b.u8[i * 4] + b.u8[i * 4 + 1] + b.u8[i * 4 + 2] + b.u8[i * 4 + 3]);
                    const uint16_t sa = static_cast<uint16_t>(a.u8[i * 4] + a.u8[i * 4 + 1] + a.u8[i * 4 + 2] + a.u8[i * 4 + 3]);
                    state_.gpr[rt].u16[i * 2 + 0] = sb;
                    state_.gpr[rt].u16[i * 2 + 1] = sa;
                }
                break;
            }
            case 0x3C6u: { // MPYHH (multiply high-high halfwords -> signed word)
                for (int i = 0; i < 4; ++i) {
                    const int16_t ha = static_cast<int16_t>(state_.gpr[ra].u32[i] >> 16);
                    const int16_t hb = static_cast<int16_t>(state_.gpr[rb].u32[i] >> 16);
                    state_.gpr[rt].s32[i] = static_cast<int32_t>(ha) * static_cast<int32_t>(hb);
                }
                break;
            }
            case 0x3CEu: { // MPYHHU (multiply high-high unsigned halfwords -> u32)
                for (int i = 0; i < 4; ++i) {
                    const uint32_t ha = state_.gpr[ra].u32[i] >> 16;
                    const uint32_t hb = state_.gpr[rb].u32[i] >> 16;
                    state_.gpr[rt].u32[i] = ha * hb;
                }
                break;
            }
            case 0x346u: { // MPYHHA (multiply high-high signed halfwords & add -> s32)
                for (int i = 0; i < 4; ++i) {
                    const int16_t ha = static_cast<int16_t>(state_.gpr[ra].u32[i] >> 16);
                    const int16_t hb = static_cast<int16_t>(state_.gpr[rb].u32[i] >> 16);
                    state_.gpr[rt].s32[i] = state_.gpr[rt].s32[i] + static_cast<int32_t>(ha) * static_cast<int32_t>(hb);
                }
                break;
            }
            case 0x34Eu: { // MPYHHAU (multiply high-high unsigned halfwords & add -> u32)
                for (int i = 0; i < 4; ++i) {
                    const uint32_t ha = state_.gpr[ra].u32[i] >> 16;
                    const uint32_t hb = state_.gpr[rb].u32[i] >> 16;
                    state_.gpr[rt].u32[i] = state_.gpr[rt].u32[i] + ha * hb;
                }
                break;
            }
            case 0x250u: { // CGTB (compare greater than signed byte)
                for (int i = 0; i < 16; ++i) {
                    state_.gpr[rt].u8[i] = static_cast<int8_t>(state_.gpr[ra].u8[i]) > static_cast<int8_t>(state_.gpr[rb].u8[i]) ? 0xFFu : 0x00u;
                }
                break;
            }
            case 0x2D0u: { // CLGTB (compare logical greater than unsigned byte)
                for (int i = 0; i < 16; ++i) {
                    state_.gpr[rt].u8[i] = state_.gpr[ra].u8[i] > state_.gpr[rb].u8[i] ? 0xFFu : 0x00u;
                }
                break;
            }
            case 0x3D0u: { // CEQB (compare equal byte)
                for (int i = 0; i < 16; ++i) {
                    state_.gpr[rt].u8[i] = state_.gpr[ra].u8[i] == state_.gpr[rb].u8[i] ? 0xFFu : 0x00u;
                }
                break;
            }
            case 0x2B4u: { // CNTB (count ones in bytes)
                for (int i = 0; i < 16; ++i) {
                    state_.gpr[rt].u8[i] = static_cast<uint8_t>(__builtin_popcount(state_.gpr[ra].u8[i]));
                }
                break;
            }
            case 0x3B8u: { // FESD (float extend single to double, even lanes -> double pairs)
                const double d0 = static_cast<double>(state_.gpr[ra].f32[1]);
                const double d1 = static_cast<double>(state_.gpr[ra].f32[3]);
                state_.gpr[rt].f64[0] = d0;
                state_.gpr[rt].f64[1] = d1;
                break;
            }
            case 0x3B9u: { // FRDS (float round double to single, double pairs -> even lanes)
                const float f0 = static_cast<float>(state_.gpr[ra].f64[0]);
                const float f1 = static_cast<float>(state_.gpr[ra].f64[1]);
                state_.gpr[rt] = V128{};
                state_.gpr[rt].f32[1] = f0;
                state_.gpr[rt].f32[3] = f1;
                break;
            }
            case 0x2C4u: spu_add_f32(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]); break; // FA
            case 0x2C5u: spu_sub_f32(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]); break; // FS
            case 0x2C6u: spu_mul_f32(state_.gpr[rt], state_.gpr[ra], state_.gpr[rb]); break; // FM
            case 0x1C4u: { // LQX
                const uint32_t addr = (state_.gpr[ra].u32[0] + state_.gpr[rb].u32[0]) & (kSpuLsMask & ~0xFu);
                spu_read_v128_be(local_store_.data(), addr, state_.gpr[rt]);
                break;
            }
            case 0x144u: { // STQX
                const uint32_t addr = (state_.gpr[ra].u32[0] + state_.gpr[rb].u32[0]) & (kSpuLsMask & ~0xFu);
                spu_write_v128_be(local_store_.data(), addr, state_.gpr[rt]);
                break;
            }
            case 0x128u: { // BIZ (branch indirect if zero word)
                if (state_.gpr[rt].u32[0] == 0u) {
                    state_.npc = state_.gpr[ra].u32[0] & (kSpuLsMask & ~3u);
                }
                break;
            }
            case 0x129u: { // BINZ (branch indirect if not zero word)
                if (state_.gpr[rt].u32[0] != 0u) {
                    state_.npc = state_.gpr[ra].u32[0] & (kSpuLsMask & ~3u);
                }
                break;
            }
            case 0x12Au: { // BIHZ (branch indirect if zero halfword)
                if (state_.gpr[rt].u16[0] == 0u) {
                    state_.npc = state_.gpr[ra].u32[0] & (kSpuLsMask & ~3u);
                }
                break;
            }
            case 0x12Bu: { // BIHNZ (branch indirect if not zero halfword)
                if (state_.gpr[rt].u16[0] != 0u) {
                    state_.npc = state_.gpr[ra].u32[0] & (kSpuLsMask & ~3u);
                }
                break;
            }
            case 0x1A9u: { // BISL (branch indirect and set link)
                const uint32_t target = state_.gpr[ra].u32[0] & (kSpuLsMask & ~3u);
                const uint32_t ret = state_.npc;
                state_.gpr[rt] = V128{};
                state_.gpr[rt].u32[0] = ret;
                state_.npc = target;
                break;
            }
            case 0x1FDu: { // ROTQMBYI (rotate quadword & mask by bytes immediate)
                const uint32_t s = (0u - static_cast<uint32_t>(sign_extend(rb, 7))) & 0x1Fu;
                const V128 a = state_.gpr[ra];
                V128 res{};
                for (uint32_t i = 0; i < 16; ++i) {
                    res.u8[i] = (i + s < 16u) ? a.u8[i + s] : 0u;
                }
                state_.gpr[rt] = res;
                break;
            }
            case 0x342u: { // CGX (carry generate extended)
                for (int i = 0; i < 4; ++i) {
                    const uint64_t a = state_.gpr[ra].u32[i];
                    const uint64_t b = state_.gpr[rb].u32[i];
                    const uint64_t c = state_.gpr[rt].u32[i] & 1u;
                    state_.gpr[rt].u32[i] = (a + b + c) > 0xFFFFFFFFull ? 1u : 0u;
                }
                break;
            }
            case 0x343u: { // BGX (borrow generate extended)
                for (int i = 0; i < 4; ++i) {
                    const uint64_t a = state_.gpr[ra].u32[i];
                    const uint64_t b = state_.gpr[rb].u32[i];
                    const uint64_t c = state_.gpr[rt].u32[i] & 1u;
                    state_.gpr[rt].u32[i] = (b >= a + (1u - c)) ? 1u : 0u;
                }
                break;
            }
            case 0x3C7u: { // MPYS (multiply and shift right)
                for (int i = 0; i < 4; ++i) {
                    const int32_t a = static_cast<int16_t>(state_.gpr[ra].u32[i] & 0xFFFFu);
                    const int32_t b = static_cast<int16_t>(state_.gpr[rb].u32[i] & 0xFFFFu);
                    state_.gpr[rt].s32[i] = (a * b) >> 16;
                }
                break;
            }
            case 0x2CAu: { // FCMGT (floating compare magnitude greater than)
                for (int i = 0; i < 4; ++i) {
                    const float fa = state_.gpr[ra].f32[i];
                    const float fb = state_.gpr[rb].f32[i];
                    state_.gpr[rt].u32[i] = (std::fabs(fa) > std::fabs(fb)) ? 0xFFFFFFFFu : 0u;
                }
                break;
            }
            case 0x3CAu: { // FCMEQ (floating compare magnitude equal)
                for (int i = 0; i < 4; ++i) {
                    const float fa = state_.gpr[ra].f32[i];
                    const float fb = state_.gpr[rb].f32[i];
                    state_.gpr[rt].u32[i] = (std::fabs(fa) == std::fabs(fb)) ? 0xFFFFFFFFu : 0u;
                }
                break;
            }
            case 0x3D4u: { // FI (floating interpolate)
                state_.gpr[rt] = state_.gpr[rb];
                break;
            }
            case 0x2CCu: { // DFA (double floating add)
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = state_.gpr[ra].f64[i] + state_.gpr[rb].f64[i];
                break;
            }
            case 0x2CDu: { // DFS (double floating subtract)
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = state_.gpr[ra].f64[i] - state_.gpr[rb].f64[i];
                break;
            }
            case 0x2CEu: { // DFM (double floating multiply)
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = state_.gpr[ra].f64[i] * state_.gpr[rb].f64[i];
                break;
            }
            case 0x35Cu: { // DFMA (double floating multiply-add: rt = ra*rb + rt)
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = state_.gpr[ra].f64[i] * state_.gpr[rb].f64[i] + state_.gpr[rt].f64[i];
                break;
            }
            case 0x35Du: { // DFMS (double floating multiply-sub: rt = ra*rb - rt)
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = state_.gpr[ra].f64[i] * state_.gpr[rb].f64[i] - state_.gpr[rt].f64[i];
                break;
            }
            case 0x35Eu: { // DFNMS (double floating negate multiply-sub: rt = rt - ra*rb)
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = state_.gpr[rt].f64[i] - state_.gpr[ra].f64[i] * state_.gpr[rb].f64[i];
                break;
            }
            case 0x35Fu: { // DFNMA (double floating negate multiply-add: rt = -(ra*rb + rt))
                for (int i = 0; i < 2; ++i) state_.gpr[rt].f64[i] = -(state_.gpr[ra].f64[i] * state_.gpr[rb].f64[i] + state_.gpr[rt].f64[i]);
                break;
            }
            case 0x2C3u: { // DFCGT (double floating compare greater than)
                for (int i = 0; i < 2; ++i) {
                    const uint64_t m = (state_.gpr[ra].f64[i] > state_.gpr[rb].f64[i]) ? 0xFFFFFFFFFFFFFFFFull : 0ull;
                    state_.gpr[rt].u64[i] = m;
                }
                break;
            }
            case 0x2CBu: { // DFCMGT (double floating compare magnitude greater than)
                for (int i = 0; i < 2; ++i) {
                    const uint64_t m = (std::fabs(state_.gpr[ra].f64[i]) > std::fabs(state_.gpr[rb].f64[i])) ? 0xFFFFFFFFFFFFFFFFull : 0ull;
                    state_.gpr[rt].u64[i] = m;
                }
                break;
            }
            case 0x3C3u: { // DFCEQ (double floating compare equal)
                for (int i = 0; i < 2; ++i) {
                    const uint64_t m = (state_.gpr[ra].f64[i] == state_.gpr[rb].f64[i]) ? 0xFFFFFFFFFFFFFFFFull : 0ull;
                    state_.gpr[rt].u64[i] = m;
                }
                break;
            }
            case 0x3CBu: { // DFCMEQ (double floating compare magnitude equal)
                for (int i = 0; i < 2; ++i) {
                    const uint64_t m = (std::fabs(state_.gpr[ra].f64[i]) == std::fabs(state_.gpr[rb].f64[i])) ? 0xFFFFFFFFFFFFFFFFull : 0ull;
                    state_.gpr[rt].u64[i] = m;
                }
                break;
            }
            case 0x3BFu: { // DFTSV (double floating test special value)
                const uint32_t mask = rb & 0x7Fu;
                for (int i = 0; i < 2; ++i) {
                    const double v = state_.gpr[ra].f64[i];
                    const bool neg = std::signbit(v);
                    const int cls = std::fpclassify(v);
                    bool hit = false;
                    if ((mask & 0x40u) && cls == FP_NAN) hit = true;
                    if ((mask & 0x20u) && cls == FP_INFINITE && !neg) hit = true;
                    if ((mask & 0x10u) && cls == FP_INFINITE && neg) hit = true;
                    if ((mask & 0x08u) && cls == FP_ZERO && !neg) hit = true;
                    if ((mask & 0x04u) && cls == FP_ZERO && neg) hit = true;
                    if ((mask & 0x02u) && cls == FP_SUBNORMAL && !neg) hit = true;
                    if ((mask & 0x01u) && cls == FP_SUBNORMAL && neg) hit = true;
                    state_.gpr[rt].u64[i] = hit ? 0xFFFFFFFFFFFFFFFFull : 0ull;
                }
                break;
            }
            case 0x398u: { // FSCRRD (read floating-point status & control register)
                state_.gpr[rt] = state_.fpscr;
                break;
            }
            case 0x3BAu: { // FSCRWR (write floating-point status & control register)
                state_.fpscr = state_.gpr[ra];
                break;
            }
            case 0x1A8u: { // BI
                state_.npc = state_.gpr[ra].u32[0] & (kSpuLsMask & ~3u);
                break;
            }
            case 0x00Fu: { // RCHCNT
                uint32_t cnt = 0;
                switch (ra) {
                    case 0u:  cnt = (state_.event_status & state_.event_mask) ? 1u : (state_.event_status ? 1u : 0u); break;
                    case 3u:  cnt = state_.sig_notify1_pending ? 1u : 0u; break;
                    case 4u:  cnt = state_.sig_notify2_pending ? 1u : 0u; break;
                    case 8u:  cnt = 1u; break; // SPU_RdDec
                    case 11u: cnt = 1u; break; // SPU_RdEventMask
                    case 12u: cnt = 1u; break; // MFC_RdTagMask
                    case 13u: cnt = 1u; break; // SPU_RdMachStat
                    case 23u: cnt = 1u; break; // MFC_WrTagUpdate
                    case 24u: cnt = state_.mfc_tag_status ? 1u : 0u; break;
                    case 25u: cnt = state_.mfc_list_stall_stat ? 1u : 0u; break;
                    case 27u: cnt = state_.mfc_atomic_status_pending ? 1u : 0u; break;
                    case 28u: cnt = (state_.out_mbox_count < kSpuOutMboxDepth) ? 1u : 0u; break; // free slots
                    case 29u: cnt = state_.in_mbox_count; break;
                    case 30u: cnt = (state_.out_intr_mbox_count < 1u) ? 1u : 0u; break;
                    default:  cnt = 0; break;
                }
                state_.gpr[rt] = V128{};
                state_.gpr[rt].u32[0] = cnt;
                break;
            }
            case 0x00Du: { // RDCH
                uint32_t val = 0;
                switch (ra) {
                    case 0u:  val = state_.event_status; break;
                    case 3u:
                        val = state_.sig_notify1;
                        state_.sig_notify1 = 0;
                        state_.sig_notify1_pending = false;
                        break;
                    case 4u:
                        val = state_.sig_notify2;
                        state_.sig_notify2 = 0;
                        state_.sig_notify2_pending = false;
                        break;
                    case 8u:  val = state_.decrementer; break; // SPU_RdDec
                    case 11u: val = state_.event_mask; break;  // SPU_RdEventMask
                    case 12u: val = state_.mfc_tag_mask; break; // MFC_RdTagMask
                    case 13u: val = state_.mach_stat; break;   // SPU_RdMachStat
                    case 24u:
                        val = state_.mfc_tag_mask ? (state_.mfc_tag_status & state_.mfc_tag_mask) : state_.mfc_tag_status;
                        break;
                    case 25u: val = state_.mfc_list_stall_stat; break;
                    case 27u:
                        val = state_.mfc_atomic_status;
                        state_.mfc_atomic_status_pending = false;
                        break;
                    case 29u: // SPU_RdInMbox
                        if (state_.in_mbox_count > 0) {
                            val = state_.in_mbox[state_.in_mbox_head];
                            state_.in_mbox_head = (state_.in_mbox_head + 1u) % kSpuInMboxDepth;
                            state_.in_mbox_count--;
                        }
                        break;
                    default:  val = 0; break;
                }
                state_.gpr[rt] = V128{};
                state_.gpr[rt].u32[0] = val;
                break;
            }
            case 0x10Du: { // WRCH
                const uint32_t val = state_.gpr[rt].u32[0];
                switch (ra) {
                    case 1u:  state_.event_mask = val; break;
                    case 2u:  state_.event_status &= ~val; break; // SPU_WrEventAck
                    case 7u: // SPU_WrDec
                        state_.decrementer = val;
                        state_.decrementer_running = true;
                        state_.event_status &= ~(1u << 5); // clear prior timer event on reload
                        break;
                    case 16u: state_.mfc_lsa = val; break;
                    case 17u: state_.mfc_ea_high = val; break;
                    case 18u: state_.mfc_ea_low = val; break;
                    case 19u: state_.mfc_size = val; break;
                    case 20u: state_.mfc_tag = val & 31u; break;
                    case 21u: {
                        MfcCommand cmd{state_.mfc_lsa, state_.mfc_ea_low, state_.mfc_ea_high, state_.mfc_size, state_.mfc_tag, val};
                        handled = ExecuteMfcDma(cmd);
                        break;
                    }
                    case 22u: state_.mfc_tag_mask = val; break;
                    case 23u: { // MFC_WrTagUpdate
                        state_.mfc_tag_update_mode = val & 3u;
                        const uint32_t masked = state_.mfc_tag_status & state_.mfc_tag_mask;
                        const bool satisfied =
                            (state_.mfc_tag_update_mode == 0u) ||
                            (state_.mfc_tag_update_mode == 1u && masked != 0u) ||
                            (state_.mfc_tag_update_mode == 2u && state_.mfc_tag_mask != 0u && masked == state_.mfc_tag_mask);
                        if (satisfied) {
                            state_.event_status |= 0x0001u; // MFC_TAG_UPDATE_EVENT
                        }
                        break;
                    }
                    case 26u: state_.mfc_list_stall_stat &= ~val; break;    // MFC_WrListStallAck
                    case 28u: // SPU_WrOutMbox
                        state_.out_mbox = val;
                        state_.out_mbox_count = 1u;
                        break;
                    case 30u: // SPU_WrOutIntrMbox
                        state_.out_intr_mbox = val;
                        state_.out_intr_mbox_count = 1u;
                        break;
                    default: break;
                }
                break;
            }
            case 0x00cu: { // MFSPR (SPU SPR 0 = SRR0)
                const uint32_t val = (ra == 0u) ? state_.srr0 : 0u;
                state_.gpr[rt].u32[0] = val;
                state_.gpr[rt].u32[1] = 0u;
                state_.gpr[rt].u32[2] = 0u;
                state_.gpr[rt].u32[3] = 0u;
                break;
            }
            case 0x10cu: { // MTSPR (SPU SPR 0 = SRR0)
                if (ra == 0u) {
                    state_.srr0 = state_.gpr[rt].u32[0] & kSpuLsMask & ~3u;
                }
                break;
            }
            case 0x1aau: { // IRET (Interrupt Return)
                const uint32_t d_bit = (raw >> 19) & 1u;
                const uint32_t e_bit = (raw >> 18) & 1u;
                if (e_bit) state_.interrupts_enabled = true;
                else if (d_bit) state_.interrupts_enabled = false;
                state_.npc = state_.srr0 & kSpuLsMask & ~3u;
                break;
            }
            case 0x1abu: { // BISLED (Branch Indirect and Set Link if External Data)
                const uint32_t d_bit = (raw >> 19) & 1u;
                const uint32_t e_bit = (raw >> 18) & 1u;
                if (e_bit) state_.interrupts_enabled = true;
                else if (d_bit) state_.interrupts_enabled = false;
                const uint32_t target = state_.gpr[ra].u32[0] & kSpuLsMask & ~3u;
                state_.gpr[rt].u32[0] = (state_.pc + 4u) & kSpuLsMask;
                state_.gpr[rt].u32[1] = 0u;
                state_.gpr[rt].u32[2] = 0u;
                state_.gpr[rt].u32[3] = 0u;
                if (state_.event_status != 0u) {
                    state_.npc = target;
                }
                break;
            }
            default:
                state_.stop_reason = SpuStopReason::UnimplementedOpcode;
                handled = false;
                break;
        }
    }

    if (handled) {
        state_.executed_instructions++;
        const bool is_wrdec = (((raw >> 21) & 0x7FFu) == 0x10Du) && (((raw >> 7) & 0x7Fu) == 7u);
        if (state_.decrementer_running && !is_wrdec) {
            const uint32_t prev = state_.decrementer;
            state_.decrementer = prev - 1u;
            if (prev == 0u) {
                state_.event_status |= (1u << 5); // SPU_EVENT_TM (decrementer event)
            }
        }
        state_.pc = state_.npc;
    }
    return handled;
}

uint32_t SpuInterpreter::BasicBlockHitCount(uint32_t pc) const {
    if (bb_hits_.empty()) return 0u;
    return bb_hits_[(pc >> 2) & (kBasicBlockTableSize - 1u)];
}

uint64_t SpuInterpreter::Run(uint64_t max_instructions) {
    uint64_t count = 0;
    uint32_t prev_pc = 0xFFFFFFFFu;
    while (count < max_instructions) {
        const uint32_t cur_pc = state_.pc;
        if (cur_pc != prev_pc + 4u && !bb_hits_.empty()) {
            uint32_t& hits = bb_hits_[(cur_pc >> 2) & (kBasicBlockTableSize - 1u)];
            hits++;
            if (hits == kHotBlockThreshold) {
                state_.hot_blocks_detected++;
            }
        }
        prev_pc = cur_pc;
        if (!Step()) break;
        count++;
    }
    return count;
}

uint64_t SpuInterpreter::RunBasicBlock(uint64_t max_instructions) {
    uint64_t count = 0;
    if (max_instructions == 0u) return 0u;
    if (!bb_hits_.empty()) {
        uint32_t& hits = bb_hits_[(state_.pc >> 2) & (kBasicBlockTableSize - 1u)];
        hits++;
        if (hits == kHotBlockThreshold) {
            state_.hot_blocks_detected++;
        }
    }
    while (count < max_instructions) {
        const uint32_t cur_pc = state_.pc;
        if (!Step()) break;
        count++;
        if (state_.pc != cur_pc + 4u) break;
    }
    return count;
}

} // namespace rpcs3_wasm
