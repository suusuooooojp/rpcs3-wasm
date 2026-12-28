#include "cpu/ppu_interpreter.h"
#include "platform/memory_budget.h"
#include "platform/platform_runtime.h"

#include <cmath>
#include <cstring>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

namespace rpcs3_wasm {

namespace {

inline uint32_t rotl32(uint32_t v, uint32_t n) {
    n &= 31u;
    return (v << n) | (v >> ((32u - n) & 31u));
}

inline uint32_t build_mask32(uint32_t mb, uint32_t me) {
    uint32_t begin = 0xFFFFFFFFu >> mb;
    uint32_t end = (me == 31u) ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> (me + 1u));
    if (mb <= me) return begin & end;
    return begin | end;
}

inline void vmx_add_f32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    v128_t va = wasm_v128_load(a.f32);
    v128_t vb = wasm_v128_load(b.f32);
    wasm_v128_store(dst.f32, wasm_f32x4_add(va, vb));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] + b.f32[i];
#endif
}

inline void vmx_sub_f32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    v128_t va = wasm_v128_load(a.f32);
    v128_t vb = wasm_v128_load(b.f32);
    wasm_v128_store(dst.f32, wasm_f32x4_sub(va, vb));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] - b.f32[i];
#endif
}

inline void vmx_madd_f32(V128& dst, const V128& a, const V128& b, const V128& c) {
#if defined(__wasm_simd128__)
    v128_t va = wasm_v128_load(a.f32);
    v128_t vb = wasm_v128_load(b.f32);
    v128_t vc = wasm_v128_load(c.f32);
    wasm_v128_store(dst.f32, wasm_f32x4_add(wasm_f32x4_mul(va, vb), vc));
#else
    for (int i = 0; i < 4; ++i) dst.f32[i] = a.f32[i] * b.f32[i] + c.f32[i];
#endif
}

inline void vmx_add_s32(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    v128_t va = wasm_v128_load(a.s32);
    v128_t vb = wasm_v128_load(b.s32);
    wasm_v128_store(dst.s32, wasm_i32x4_add(va, vb));
#else
    for (int i = 0; i < 4; ++i) dst.s32[i] = a.s32[i] + b.s32[i];
#endif
}

inline void vmx_and(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_v128_and(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] & b.u32[i];
#endif
}

inline void vmx_or(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_v128_or(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] | b.u32[i];
#endif
}

inline void vmx_xor(V128& dst, const V128& a, const V128& b) {
#if defined(__wasm_simd128__)
    wasm_v128_store(dst.u32, wasm_v128_xor(wasm_v128_load(a.u32), wasm_v128_load(b.u32)));
#else
    for (int i = 0; i < 4; ++i) dst.u32[i] = a.u32[i] ^ b.u32[i];
#endif
}

} // namespace

PpuInterpreter::PpuInterpreter(uint32_t main_mem_size) {
    decode_cache_.resize(kDecodeCacheSize);
    MemoryBudget::Instance().TryReserve(
        MemoryCategory::EmulatorCache,
        static_cast<uint64_t>(decode_cache_.size() * sizeof(PpuDecodedInsn)));
    AllocateMemory(main_mem_size);
    MemoryBudget::Instance().RegisterEvictionCallback(
        "ppu_decode_cache",
        [this](uint64_t) -> uint64_t { return this->ClearDecodeCache(); });
}

PpuInterpreter::~PpuInterpreter() {
    if (!memory_.empty()) {
        MemoryBudget::Instance().Release(MemoryCategory::WasmLinear, memory_.size());
    }
    if (!decode_cache_.empty()) {
        MemoryBudget::Instance().Release(
            MemoryCategory::EmulatorCache,
            static_cast<uint64_t>(decode_cache_.size() * sizeof(PpuDecodedInsn)));
    }
}

bool PpuInterpreter::AllocateMemory(uint32_t size_bytes) {
    if (!memory_.empty()) {
        MemoryBudget::Instance().Release(MemoryCategory::WasmLinear, memory_.size());
        memory_.clear();
    }
    if (size_bytes == 0) return true;
    if (!MemoryBudget::Instance().TryReserve(MemoryCategory::WasmLinear, size_bytes)) {
        return false;
    }
    memory_.assign(size_bytes, 0);
    return true;
}

void PpuInterpreter::Reset() {
    state_ = PpuState{};
    if (!memory_.empty()) {
        std::memset(memory_.data(), 0, memory_.size());
    }
    ClearDecodeCache();
}

uint64_t PpuInterpreter::ClearDecodeCache() {
    for (auto& entry : decode_cache_) {
        entry.pc = 0xFFFFFFFFu;
    }
    // Metadata stays allocated; return logical bytes cleared for reporting.
    return 0;
}

void PpuInterpreter::SetSyscallHandler(SyscallHandler handler) {
    syscall_handler_ = std::move(handler);
}

bool PpuInterpreter::LoadProgram(uint32_t addr, const uint8_t* data, size_t size) {
    if (addr + size > memory_.size() || addr + size < addr) return false;
    std::memcpy(memory_.data() + addr, data, size);
    ClearDecodeCache();
    return true;
}

bool PpuInterpreter::WriteBe32(uint32_t addr, uint32_t value) {
    if (addr + 4 > memory_.size() || addr + 4 < addr) return false;
    write_be32(memory_.data() + addr, value);
    return true;
}

bool PpuInterpreter::WriteBe64(uint32_t addr, uint64_t value) {
    if (addr + 8 > memory_.size() || addr + 8 < addr) return false;
    write_be64(memory_.data() + addr, value);
    return true;
}

bool PpuInterpreter::ReadBe32(uint32_t addr, uint32_t& out) const {
    if (addr + 4 > memory_.size() || addr + 4 < addr) return false;
    out = read_be32(memory_.data() + addr);
    return true;
}

bool PpuInterpreter::ReadBe64(uint32_t addr, uint64_t& out) const {
    if (addr + 8 > memory_.size() || addr + 8 < addr) return false;
    out = read_be64(memory_.data() + addr);
    return true;
}

const PpuDecodedInsn& PpuInterpreter::FetchDecode(uint32_t pc, uint32_t raw) {
    const size_t slot = (pc >> 2) & (kDecodeCacheSize - 1u);
    auto& entry = decode_cache_[slot];
    if (entry.pc == pc && entry.raw == raw) {
        state_.decode_cache_hits++;
        return entry;
    }

    state_.decode_cache_misses++;
    entry.pc = pc;
    entry.raw = raw;
    entry.op = static_cast<uint8_t>((raw >> 26) & 0x3Fu);
    entry.rd = static_cast<uint8_t>((raw >> 21) & 0x1Fu);
    entry.ra = static_cast<uint8_t>((raw >> 16) & 0x1Fu);
    entry.rb = static_cast<uint8_t>((raw >> 11) & 0x1Fu);
    entry.rc = static_cast<uint8_t>((raw >> 6) & 0x1Fu);
    entry.me = static_cast<uint8_t>((raw >> 1) & 0x1Fu);
    entry.xo = static_cast<uint16_t>((raw >> 1) & 0x3FFu);
    entry.uimm = static_cast<uint16_t>(raw & 0xFFFFu);
    entry.simm = static_cast<int32_t>(static_cast<int16_t>(entry.uimm));
    entry.rc_bit = (raw & 1u) != 0;
    entry.lk_bit = (raw & 1u) != 0;
    entry.aa_bit = (raw & 2u) != 0;
    return entry;
}

void PpuInterpreter::UpdateCrFieldSigned(int field, int64_t a, int64_t b) {
    uint32_t bits = 0;
    if (a < b) bits = 0x8u;
    else if (a > b) bits = 0x4u;
    else bits = 0x2u;
    if (state_.xer & 0x80000000u) bits |= 0x1u;
    const uint32_t shift = static_cast<uint32_t>((7 - field) * 4);
    state_.cr = (state_.cr & ~(0xFu << shift)) | (bits << shift);
}

void PpuInterpreter::UpdateCrFieldUnsigned(int field, uint64_t a, uint64_t b) {
    uint32_t bits = 0;
    if (a < b) bits = 0x8u;
    else if (a > b) bits = 0x4u;
    else bits = 0x2u;
    if (state_.xer & 0x80000000u) bits |= 0x1u;
    const uint32_t shift = static_cast<uint32_t>((7 - field) * 4);
    state_.cr = (state_.cr & ~(0xFu << shift)) | (bits << shift);
}

void PpuInterpreter::UpdateCrFieldFloat(int field, double a, double b) {
    uint32_t bits = 0;
    if (std::isnan(a) || std::isnan(b)) bits = 0x1u; // Unordered
    else if (a < b) bits = 0x8u;
    else if (a > b) bits = 0x4u;
    else bits = 0x2u;
    const uint32_t shift = static_cast<uint32_t>((7 - field) * 4);
    state_.cr = (state_.cr & ~(0xFu << shift)) | (bits << shift);
}

void PpuInterpreter::UpdateCr0Signed(int64_t value) {
    UpdateCrFieldSigned(0, value, 0);
}

bool PpuInterpreter::ExecOpcode4(const PpuDecodedInsn& insn) {
    const uint32_t vop = insn.raw & 0x7FFu;
    const uint32_t vop_ma = insn.raw & 0x3Fu;
    auto& vd = state_.vr[insn.rd];
    const auto& va = state_.vr[insn.ra];
    const auto& vb = state_.vr[insn.rb];
    const auto& vc = state_.vr[insn.rc];

    if (vop_ma == 46u) { // VMADDFP
        vmx_madd_f32(vd, va, vc, vb);
        return true;
    }

    switch (vop) {
        case 10u:   vmx_add_f32(vd, va, vb); return true; // VADDFP
        case 74u:   vmx_sub_f32(vd, va, vb); return true; // VSUBFP
        case 128u:  vmx_add_s32(vd, va, vb); return true; // VADDSWS
        case 1028u: vmx_and(vd, va, vb);     return true; // VAND
        case 1156u: vmx_or(vd, va, vb);      return true; // VOR
        case 1220u: vmx_xor(vd, va, vb);     return true; // VXOR
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::ExecOpcode19(const PpuDecodedInsn& insn) {
    switch (insn.xo) {
        case 16u: { // BCLR / BLR
            const uint32_t bo = insn.rd;
            const uint32_t bi = insn.ra;
            bool ctr_ok = true;
            if (!(bo & 0x4u)) {
                state_.ctr--;
                ctr_ok = (bo & 0x2u) ? (state_.ctr == 0) : (state_.ctr != 0);
            }
            const uint32_t cr_bit = (state_.cr >> (31u - bi)) & 1u;
            const bool cond_ok = (bo & 0x10u) || (cr_bit == ((bo >> 3) & 1u));
            const uint64_t next_lr = state_.cia + 4u;
            if (ctr_ok && cond_ok) {
                state_.nia = static_cast<uint32_t>(state_.lr & ~3ULL);
            }
            if (insn.lk_bit) state_.lr = next_lr;
            return true;
        }
        case 528u: { // BCCTR / BCTR
            const uint32_t bo = insn.rd;
            const uint32_t bi = insn.ra;
            const uint32_t cr_bit = (state_.cr >> (31u - bi)) & 1u;
            const bool cond_ok = (bo & 0x10u) || (cr_bit == ((bo >> 3) & 1u));
            const uint64_t next_lr = state_.cia + 4u;
            if (cond_ok) {
                state_.nia = static_cast<uint32_t>(state_.ctr & ~3ULL);
            }
            if (insn.lk_bit) state_.lr = next_lr;
            return true;
        }
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::ExecOpcode31(const PpuDecodedInsn& insn) {
    const uint32_t xo9 = (insn.raw >> 1) & 0x1FFu;
    switch (insn.xo) {
        case 0u: { // CMP
            const int field = (insn.rd >> 2) & 7;
            const bool l = (insn.rd & 1u) != 0;
            if (l) UpdateCrFieldSigned(field, static_cast<int64_t>(state_.gpr[insn.ra]), static_cast<int64_t>(state_.gpr[insn.rb]));
            else UpdateCrFieldSigned(field, static_cast<int32_t>(state_.gpr[insn.ra]), static_cast<int32_t>(state_.gpr[insn.rb]));
            return true;
        }
        case 32u: { // CMPL
            const int field = (insn.rd >> 2) & 7;
            const bool l = (insn.rd & 1u) != 0;
            if (l) UpdateCrFieldUnsigned(field, state_.gpr[insn.ra], state_.gpr[insn.rb]);
            else UpdateCrFieldUnsigned(field, static_cast<uint32_t>(state_.gpr[insn.ra]), static_cast<uint32_t>(state_.gpr[insn.rb]));
            return true;
        }
        case 23u: { // LWZX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) {
                state_.trap_reason = PpuTrapReason::MemoryFault;
                state_.trap_info = addr;
                return false;
            }
            state_.gpr[insn.rd] = v;
            return true;
        }
        case 151u: { // STWX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (!WriteBe32(addr, static_cast<uint32_t>(state_.gpr[insn.rd]))) {
                state_.trap_reason = PpuTrapReason::MemoryFault;
                state_.trap_info = addr;
                return false;
            }
            return true;
        }
        case 24u: { // SLW
            const uint32_t sh = static_cast<uint32_t>(state_.gpr[insn.rb] & 0x3Fu);
            const uint32_t res = (sh >= 32u) ? 0u : (static_cast<uint32_t>(state_.gpr[insn.rd]) << sh);
            state_.gpr[insn.ra] = res;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(res));
            return true;
        }
        case 536u: { // SRW
            const uint32_t sh = static_cast<uint32_t>(state_.gpr[insn.rb] & 0x3Fu);
            const uint32_t res = (sh >= 32u) ? 0u : (static_cast<uint32_t>(state_.gpr[insn.rd]) >> sh);
            state_.gpr[insn.ra] = res;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(res));
            return true;
        }
        case 28u: { // AND
            state_.gpr[insn.ra] = state_.gpr[insn.rd] & state_.gpr[insn.rb];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 444u: { // OR (also MR when rs == rb)
            state_.gpr[insn.ra] = state_.gpr[insn.rd] | state_.gpr[insn.rb];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 316u: { // XOR
            state_.gpr[insn.ra] = state_.gpr[insn.rd] ^ state_.gpr[insn.rb];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 339u: { // MFSPR
            const uint32_t spr = ((insn.rb & 0x1Fu) << 5) | (insn.ra & 0x1Fu);
            switch (spr) {
                case 1u: state_.gpr[insn.rd] = state_.xer; return true;
                case 8u: state_.gpr[insn.rd] = state_.lr;  return true;
                case 9u: state_.gpr[insn.rd] = state_.ctr; return true;
                default:
                    state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
                    state_.trap_info = insn.raw;
                    return false;
            }
        }
        case 467u: { // MTSPR
            const uint32_t spr = ((insn.rb & 0x1Fu) << 5) | (insn.ra & 0x1Fu);
            switch (spr) {
                case 1u: state_.xer = static_cast<uint32_t>(state_.gpr[insn.rd]); return true;
                case 8u: state_.lr  = state_.gpr[insn.rd]; return true;
                case 9u: state_.ctr = state_.gpr[insn.rd]; return true;
                default:
                    state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
                    state_.trap_info = insn.raw;
                    return false;
            }
        }
        case 4u: { // TW
            state_.trap_reason = PpuTrapReason::TrapInstruction;
            state_.trap_info = insn.raw;
            return false;
        }
        default:
            break;
    }

    switch (xo9) {
        case 266u: { // ADD
            state_.gpr[insn.rd] = state_.gpr[insn.ra] + state_.gpr[insn.rb];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 10u: { // ADDC
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const uint64_t r = a + b;
            state_.gpr[insn.rd] = r;
            if (r < a) state_.xer |= 0x20000000u;
            else state_.xer &= ~0x20000000u;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 40u: { // SUBF
            state_.gpr[insn.rd] = state_.gpr[insn.rb] - state_.gpr[insn.ra];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 235u: { // MULLW
            const int64_t a = static_cast<int32_t>(state_.gpr[insn.ra]);
            const int64_t b = static_cast<int32_t>(state_.gpr[insn.rb]);
            state_.gpr[insn.rd] = static_cast<uint64_t>(a * b);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 491u: { // DIVW
            const int32_t a = static_cast<int32_t>(state_.gpr[insn.ra]);
            const int32_t b = static_cast<int32_t>(state_.gpr[insn.rb]);
            if (b != 0 && !(a == INT32_MIN && b == -1)) {
                state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(a / b));
            }
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::ExecOpcode59(const PpuDecodedInsn& insn) {
    const uint32_t xo5 = (insn.raw >> 1) & 0x1Fu;
    switch (xo5) {
        case 18u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] / state_.fpr[insn.rb]); return true; // FDIVS
        case 20u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] - state_.fpr[insn.rb]); return true; // FSUBS
        case 21u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] + state_.fpr[insn.rb]); return true; // FADDS
        case 25u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] * state_.fpr[insn.rc]); return true; // FMULS
        case 29u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] * state_.fpr[insn.rc] + state_.fpr[insn.rb]); return true; // FMADDS
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::ExecOpcode63(const PpuDecodedInsn& insn) {
    const uint32_t xo5 = (insn.raw >> 1) & 0x1Fu;
    switch (insn.xo) {
        case 0u: { // FCMPU
            const int field = (insn.rd >> 2) & 7;
            UpdateCrFieldFloat(field, state_.fpr[insn.ra], state_.fpr[insn.rb]);
            return true;
        }
        case 72u: { // FMR
            state_.fpr[insn.rd] = state_.fpr[insn.rb];
            return true;
        }
        default:
            break;
    }
    switch (xo5) {
        case 18u: state_.fpr[insn.rd] = state_.fpr[insn.ra] / state_.fpr[insn.rb]; return true; // FDIV
        case 20u: state_.fpr[insn.rd] = state_.fpr[insn.ra] - state_.fpr[insn.rb]; return true; // FSUB
        case 21u: state_.fpr[insn.rd] = state_.fpr[insn.ra] + state_.fpr[insn.rb]; return true; // FADD
        case 25u: state_.fpr[insn.rd] = state_.fpr[insn.ra] * state_.fpr[insn.rc]; return true; // FMUL
        case 29u: state_.fpr[insn.rd] = std::fma(state_.fpr[insn.ra], state_.fpr[insn.rc], state_.fpr[insn.rb]); return true; // FMADD
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::Step() {
    if (MemoryBudget::Instance().ShouldStopSafely()) {
        state_.trap_reason = PpuTrapReason::BudgetStop;
        return false;
    }
    if (state_.trap_reason != PpuTrapReason::None) {
        return false;
    }

    uint32_t raw = 0;
    if (!ReadBe32(state_.cia, raw)) {
        state_.trap_reason = PpuTrapReason::MemoryFault;
        state_.trap_info = state_.cia;
        return false;
    }

    state_.nia = state_.cia + 4u;
    const PpuDecodedInsn& insn = FetchDecode(state_.cia, raw);
    bool ok = true;

    switch (insn.op) {
        case 3u: { // TWI
            state_.trap_reason = PpuTrapReason::TrapInstruction;
            state_.trap_info = raw;
            ok = false;
            break;
        }
        case 4u:
            ok = ExecOpcode4(insn);
            break;
        case 7u: { // MULLI
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(state_.gpr[insn.ra]) * static_cast<int64_t>(insn.simm));
            break;
        }
        case 10u: { // CMPLI
            const int field = (insn.rd >> 2) & 7;
            const bool l = (insn.rd & 1u) != 0;
            if (l) UpdateCrFieldUnsigned(field, state_.gpr[insn.ra], insn.uimm);
            else UpdateCrFieldUnsigned(field, static_cast<uint32_t>(state_.gpr[insn.ra]), insn.uimm);
            break;
        }
        case 11u: { // CMPI
            const int field = (insn.rd >> 2) & 7;
            const bool l = (insn.rd & 1u) != 0;
            if (l) UpdateCrFieldSigned(field, static_cast<int64_t>(state_.gpr[insn.ra]), insn.simm);
            else UpdateCrFieldSigned(field, static_cast<int32_t>(state_.gpr[insn.ra]), insn.simm);
            break;
        }
        case 14u: { // ADDI / LI
            const uint64_t base = (insn.ra == 0) ? 0ULL : state_.gpr[insn.ra];
            state_.gpr[insn.rd] = base + static_cast<uint64_t>(static_cast<int64_t>(insn.simm));
            break;
        }
        case 15u: { // ADDIS / LIS
            const uint64_t base = (insn.ra == 0) ? 0ULL : state_.gpr[insn.ra];
            state_.gpr[insn.rd] = base + static_cast<uint64_t>(static_cast<int64_t>(insn.simm << 16));
            break;
        }
        case 16u: { // BC
            const uint32_t bo = insn.rd;
            const uint32_t bi = insn.ra;
            bool ctr_ok = true;
            if (!(bo & 0x4u)) {
                state_.ctr--;
                ctr_ok = (bo & 0x2u) ? (state_.ctr == 0) : (state_.ctr != 0);
            }
            const uint32_t cr_bit = (state_.cr >> (31u - bi)) & 1u;
            const bool cond_ok = (bo & 0x10u) || (cr_bit == ((bo >> 3) & 1u));
            int32_t bd = static_cast<int32_t>(static_cast<int16_t>(raw & 0xFFFCu));
            if (insn.lk_bit) state_.lr = state_.cia + 4u;
            if (ctr_ok && cond_ok) {
                state_.nia = insn.aa_bit ? static_cast<uint32_t>(bd) : (state_.cia + static_cast<uint32_t>(bd));
            }
            break;
        }
        case 17u: { // SC (LV2 Syscall)
            if (syscall_handler_) {
                const int64_t ret = syscall_handler_(state_, state_.gpr[11]);
                state_.gpr[3] = static_cast<uint64_t>(ret);
            } else {
                state_.trap_reason = PpuTrapReason::Syscall;
                state_.trap_info = static_cast<uint32_t>(state_.gpr[11]);
                ok = false;
            }
            break;
        }
        case 18u: { // B / BL / BA / BLA
            int32_t li = static_cast<int32_t>((raw & 0x03FFFFFCu) << 6) >> 6;
            if (insn.lk_bit) state_.lr = state_.cia + 4u;
            state_.nia = insn.aa_bit ? static_cast<uint32_t>(li) : (state_.cia + static_cast<uint32_t>(li));
            break;
        }
        case 19u:
            ok = ExecOpcode19(insn);
            break;
        case 21u: { // RLWINM
            const uint32_t r = rotl32(static_cast<uint32_t>(state_.gpr[insn.rd]), insn.rb);
            const uint32_t m = build_mask32(insn.rc, insn.me);
            state_.gpr[insn.ra] = r & m;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            break;
        }
        case 24u: // ORI (0x60000000 is NOP)
            state_.gpr[insn.ra] = state_.gpr[insn.rd] | insn.uimm;
            break;
        case 25u: // ORIS
            state_.gpr[insn.ra] = state_.gpr[insn.rd] | (static_cast<uint64_t>(insn.uimm) << 16);
            break;
        case 26u: // XORI
            state_.gpr[insn.ra] = state_.gpr[insn.rd] ^ insn.uimm;
            break;
        case 28u: // ANDI.
            state_.gpr[insn.ra] = state_.gpr[insn.rd] & insn.uimm;
            UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            break;
        case 31u:
            ok = ExecOpcode31(insn);
            break;
        case 32u: { // LWZ
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = v;
            break;
        }
        case 34u: { // LBZ
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr >= memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = memory_[addr];
            break;
        }
        case 36u: { // STW
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (!WriteBe32(addr, static_cast<uint32_t>(state_.gpr[insn.rd]))) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; }
            break;
        }
        case 38u: { // STB
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr >= memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            memory_[addr] = static_cast<uint8_t>(state_.gpr[insn.rd] & 0xFFu);
            break;
        }
        case 40u: { // LHZ
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 2 > memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = read_be16(memory_.data() + addr);
            break;
        }
        case 44u: { // STH
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 2 > memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be16(memory_.data() + addr, static_cast<uint16_t>(state_.gpr[insn.rd] & 0xFFFFu));
            break;
        }
        case 48u: { // LFS
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 4 > memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.fpr[insn.rd] = static_cast<double>(read_be_f32(memory_.data() + addr));
            break;
        }
        case 50u: { // LFD
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 8 > memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.fpr[insn.rd] = read_be_f64(memory_.data() + addr);
            break;
        }
        case 52u: { // STFS
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 4 > memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be_f32(memory_.data() + addr, static_cast<float>(state_.fpr[insn.rd]));
            break;
        }
        case 54u: { // STFD
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 8 > memory_.size()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be_f64(memory_.data() + addr, state_.fpr[insn.rd]);
            break;
        }
        case 58u: { // LD (ds-form)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm & ~3);
            uint64_t v = 0;
            if (!ReadBe64(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = v;
            break;
        }
        case 59u:
            ok = ExecOpcode59(insn);
            break;
        case 62u: { // STD (ds-form)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm & ~3);
            if (!WriteBe64(addr, state_.gpr[insn.rd])) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; }
            break;
        }
        case 63u:
            ok = ExecOpcode63(insn);
            break;
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = raw;
            ok = false;
            break;
    }

    if (ok) {
        state_.executed_instructions++;
        state_.cia = state_.nia;
    }
    return ok;
}

uint64_t PpuInterpreter::Run(uint64_t max_instructions) {
    uint64_t count = 0;
    while (count < max_instructions && Step()) {
        count++;
    }
    return count;
}

} // namespace rpcs3_wasm
