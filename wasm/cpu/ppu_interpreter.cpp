#include "cpu/ppu_interpreter.h"
#include "platform/memory_budget.h"
#include "platform/platform_runtime.h"

#include <atomic>
#include <cfenv>
#include <cmath>
#include <cstring>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

namespace rpcs3_wasm {

namespace {

std::atomic<uint64_t> g_res_epochs[64] = {};

inline std::atomic<uint64_t>& ResEpochSlot(uint32_t addr) {
    return g_res_epochs[(addr >> 7) & 63u];
}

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
    bb_hits_.assign(kBasicBlockTableSize, 0u);
    MemoryBudget::Instance().TryReserve(
        MemoryCategory::EmulatorCache,
        static_cast<uint64_t>(decode_cache_.size() * sizeof(PpuDecodedInsn)));
    AllocateMemory(main_mem_size);
    MemoryBudget::Instance().RegisterEvictionCallback(
        "ppu_decode_cache",
        [this](uint64_t) -> uint64_t { return this->ClearDecodeCache(); });
}

PpuInterpreter::~PpuInterpreter() {
    MemoryBudget::Instance().UnregisterEvictionCallback("ppu_decode_cache");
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
    if (!bb_hits_.empty()) {
        std::memset(bb_hits_.data(), 0, bb_hits_.size() * sizeof(uint32_t));
    }
    // Metadata stays allocated; return logical bytes cleared for reporting.
    return 0;
}

void PpuInterpreter::SetSyscallHandler(SyscallHandler handler) {
    syscall_handler_ = std::move(handler);
}

void PpuInterpreter::AttachExternalMemory(uint8_t* ptr, uint32_t size) {
    if (!memory_.empty()) {
        MemoryBudget::Instance().Release(MemoryCategory::WasmLinear, memory_.size());
        memory_.clear();
    }
    ext_mem_ = ptr;
    ext_mem_size_ = size;
    ClearDecodeCache();
}

bool PpuInterpreter::LoadProgram(uint32_t addr, const uint8_t* data, size_t size) {
    if (addr + size > MemLen() || addr + size < addr) return false;
    std::memcpy(MemPtr() + addr, data, size);
    ClearDecodeCache();
    return true;
}

bool PpuInterpreter::WriteBe32(uint32_t addr, uint32_t value) {
    if (addr + 4 > MemLen() || addr + 4 < addr) return false;
    write_be32(MemPtr() + addr, value);
    return true;
}

bool PpuInterpreter::WriteBe64(uint32_t addr, uint64_t value) {
    if (addr + 8 > MemLen() || addr + 8 < addr) return false;
    write_be64(MemPtr() + addr, value);
    return true;
}

bool PpuInterpreter::ReadBe32(uint32_t addr, uint32_t& out) const {
    if (addr + 4 > MemLen() || addr + 4 < addr) return false;
    out = read_be32(MemPtr() + addr);
    return true;
}

bool PpuInterpreter::ReadBe64(uint32_t addr, uint64_t& out) const {
    if (addr + 8 > MemLen() || addr + 8 < addr) return false;
    out = read_be64(MemPtr() + addr);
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

inline uint64_t rotl64(uint64_t v, uint32_t n) {
    n &= 63u;
    return n ? ((v << n) | (v >> (64u - n))) : v;
}

inline uint64_t mask64_left(uint32_t mb) {
    return mb == 0 ? ~0ULL : (~0ULL >> mb);
}

inline uint64_t mask64_right(uint32_t me) {
    return me == 63 ? ~0ULL : ~(~0ULL >> (me + 1u));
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
    if (vop_ma == 42u) { // VSEL
        for (int i = 0; i < 4; ++i) {
            vd.u32[i] = (va.u32[i] & ~vc.u32[i]) | (vb.u32[i] & vc.u32[i]);
        }
        return true;
    }
    if (vop_ma == 43u) { // VPERM (big-endian byte index in vc & 31 across va||vb)
        V128 res{};
        for (int i = 0; i < 16; ++i) {
            const uint32_t idx = vc.u8[i] & 31u;
            res.u8[i] = (idx < 16u) ? va.u8[15u - idx] : vb.u8[31u - idx];
        }
        vd = res;
        return true;
    }
    if (vop_ma == 44u) { // VSLDOI (shift left double by octet imm shb = (raw >> 6) & 15)
        const uint32_t shb = (insn.raw >> 6) & 15u;
        uint8_t buf[32];
        for (int i = 0; i < 16; ++i) {
            buf[i]      = va.u8[15 - i];
            buf[16 + i] = vb.u8[15 - i];
        }
        V128 res{};
        for (int i = 0; i < 16; ++i) {
            res.u8[15 - i] = buf[shb + i];
        }
        vd = res;
        return true;
    }

    switch (vop) {
        case 0x004u: { // VRLB
            for (int i = 0; i < 16; ++i) {
                const uint32_t sh = vb.u8[i] & 7u;
                vd.u8[i] = sh ? static_cast<uint8_t>((va.u8[i] << sh) | (va.u8[i] >> (8u - sh))) : va.u8[i];
            }
            return true;
        }
        case 0x044u: { // VRLH
            for (int i = 0; i < 8; ++i) {
                const uint32_t sh = vb.u16[i] & 15u;
                vd.u16[i] = sh ? static_cast<uint16_t>((va.u16[i] << sh) | (va.u16[i] >> (16u - sh))) : va.u16[i];
            }
            return true;
        }
        case 0x084u: { // VRLW
            for (int i = 0; i < 4; ++i) {
                const uint32_t sh = vb.u32[i] & 31u;
                vd.u32[i] = sh ? ((va.u32[i] << sh) | (va.u32[i] >> (32u - sh))) : va.u32[i];
            }
            return true;
        }
        case 0x304u: { // VSRAB
            for (int i = 0; i < 16; ++i) vd.u8[i] = static_cast<uint8_t>(static_cast<int8_t>(va.u8[i]) >> (vb.u8[i] & 7u));
            return true;
        }
        case 0x344u: { // VSRAH
            for (int i = 0; i < 8; ++i) vd.u16[i] = static_cast<uint16_t>(static_cast<int16_t>(va.u16[i]) >> (vb.u16[i] & 15u));
            return true;
        }
        case 0x384u: { // VSRAW
            for (int i = 0; i < 4; ++i) vd.u32[i] = static_cast<uint32_t>(static_cast<int32_t>(va.u32[i]) >> (vb.u32[i] & 31u));
            return true;
        }
        case 0x006u: { // VCMPEQUB
            for (int i = 0; i < 16; ++i) vd.u8[i] = (va.u8[i] == vb.u8[i]) ? 0xFFu : 0u;
            return true;
        }
        case 0x046u: { // VCMPEQUH
            for (int i = 0; i < 8; ++i) vd.u16[i] = (va.u16[i] == vb.u16[i]) ? 0xFFFFu : 0u;
            return true;
        }
        case 0x086u: { // VCMPEQUW
            for (int i = 0; i < 4; ++i) vd.u32[i] = (va.u32[i] == vb.u32[i]) ? 0xFFFFFFFFu : 0u;
            return true;
        }
        case 0x0C6u: { // VCMPEQFP (verified upstream PPUOpcodes.h: 0x0C6, was 0x006)
            for (int i = 0; i < 4; ++i) vd.u32[i] = (va.f32[i] == vb.f32[i]) ? 0xFFFFFFFFu : 0u;
            return true;
        }
        case 0x206u: for (int i = 0; i < 16; ++i) vd.u8[i]  = (va.u8[i]  > vb.u8[i])  ? 0xFFu : 0u;       return true; // VCMPGTUB
        case 0x246u: for (int i = 0; i < 8;  ++i) vd.u16[i] = (va.u16[i] > vb.u16[i]) ? 0xFFFFu : 0u;     return true; // VCMPGTUH
        case 0x286u: for (int i = 0; i < 4;  ++i) vd.u32[i] = (va.u32[i] > vb.u32[i]) ? 0xFFFFFFFFu : 0u; return true; // VCMPGTUW
        case 0x306u: for (int i = 0; i < 16; ++i) vd.u8[i]  = (static_cast<int8_t>(va.u8[i])   > static_cast<int8_t>(vb.u8[i]))   ? 0xFFu : 0u;       return true; // VCMPGTSB
        case 0x346u: for (int i = 0; i < 8;  ++i) vd.u16[i] = (static_cast<int16_t>(va.u16[i]) > static_cast<int16_t>(vb.u16[i])) ? 0xFFFFu : 0u;     return true; // VCMPGTSH
        case 0x386u: for (int i = 0; i < 4;  ++i) vd.u32[i] = (static_cast<int32_t>(va.u32[i]) > static_cast<int32_t>(vb.u32[i])) ? 0xFFFFFFFFu : 0u; return true; // VCMPGTSW
        case 0x10Au: { // VREFP (reciprocal estimate, Altivec special cases)
            for (int i = 0; i < 4; ++i) {
                const float x = vb.f32[i];
                if (x == 0.0f) vd.f32[i] = std::signbit(x) ? -INFINITY : INFINITY;
                else if (std::isinf(x)) vd.f32[i] = std::signbit(x) ? -0.0f : 0.0f;
                else vd.f32[i] = 1.0f / x;
            }
            return true;
        }
        case 0x14Au: { // VRSQRTEFP (reciprocal square root estimate)
            for (int i = 0; i < 4; ++i) {
                const float x = vb.f32[i];
                if (x == 0.0f) vd.f32[i] = std::signbit(x) ? -INFINITY : INFINITY;
                else if (x < 0.0f) vd.f32[i] = NAN;
                else if (std::isinf(x)) vd.f32[i] = 0.0f;
                else vd.f32[i] = 1.0f / std::sqrt(x);
            }
            return true;
        }
        case 0x18Au: { // VEXPTEFP (2^x estimate)
            for (int i = 0; i < 4; ++i) vd.f32[i] = std::exp2(vb.f32[i]);
            return true;
        }
        case 0x1CAu: { // VLOGEFP (log2(x) estimate)
            for (int i = 0; i < 4; ++i) {
                const float x = vb.f32[i];
                if (x == 0.0f) vd.f32[i] = -INFINITY;
                else if (x < 0.0f) vd.f32[i] = NAN;
                else vd.f32[i] = std::log2(x);
            }
            return true;
        }
        case 0x20Au: for (int i = 0; i < 4; ++i) vd.f32[i] = std::rint(vb.f32[i]);  return true; // VRFIN
        case 0x24Au: for (int i = 0; i < 4; ++i) vd.f32[i] = std::trunc(vb.f32[i]); return true; // VRFIZ
        case 0x28Au: for (int i = 0; i < 4; ++i) vd.f32[i] = std::ceil(vb.f32[i]);  return true; // VRFIP
        case 0x2CAu: for (int i = 0; i < 4; ++i) vd.f32[i] = std::floor(vb.f32[i]); return true; // VRFIM
        case 0x30Au: { // VCFUX (u32 -> f32 * 2^-uimm)
            const float scale = std::ldexp(1.0f, -static_cast<int>(insn.ra & 31u));
            for (int i = 0; i < 4; ++i) vd.f32[i] = static_cast<float>(vb.u32[i]) * scale;
            return true;
        }
        case 0x34Au: { // VCFSX (s32 -> f32 * 2^-uimm)
            const float scale = std::ldexp(1.0f, -static_cast<int>(insn.ra & 31u));
            for (int i = 0; i < 4; ++i) vd.f32[i] = static_cast<float>(static_cast<int32_t>(vb.u32[i])) * scale;
            return true;
        }
        case 0x38Au: { // VCTUXS (f32 * 2^uimm -> u32 sat)
            const double scale = std::ldexp(1.0, static_cast<int>(insn.ra & 31u));
            for (int i = 0; i < 4; ++i) {
                const float x = vb.f32[i];
                if (std::isnan(x)) { vd.u32[i] = 0u; state_.vscr |= 1u; }
                else {
                    const double v = static_cast<double>(x) * scale;
                    if (v >= 4294967295.0) { vd.u32[i] = 0xFFFFFFFFu; state_.vscr |= 1u; }
                    else if (v <= 0.0) { vd.u32[i] = 0u; if (v < 0.0) state_.vscr |= 1u; }
                    else vd.u32[i] = static_cast<uint32_t>(v);
                }
            }
            return true;
        }
        case 0x3CAu: { // VCTSXS (f32 * 2^uimm -> s32 sat)
            const double scale = std::ldexp(1.0, static_cast<int>(insn.ra & 31u));
            for (int i = 0; i < 4; ++i) {
                const float x = vb.f32[i];
                if (std::isnan(x)) { vd.u32[i] = 0u; state_.vscr |= 1u; }
                else {
                    const double v = static_cast<double>(x) * scale;
                    if (v >= 2147483647.0) { vd.u32[i] = 0x7FFFFFFFu; state_.vscr |= 1u; }
                    else if (v <= -2147483648.0) { vd.u32[i] = 0x80000000u; state_.vscr |= 1u; }
                    else vd.u32[i] = static_cast<uint32_t>(static_cast<int32_t>(v));
                }
            }
            return true;
        }
        case 0x08Eu: { // VPKUHUS (pack u16 -> u8 sat, va=high, vb=low)
            V128 res{};
            for (int i = 0; i < 8; ++i) {
                const uint16_t a = va.u16[i], b = vb.u16[i];
                if (a > 0xFFu) { res.u8[i + 8] = 0xFFu; state_.vscr |= 1u; } else res.u8[i + 8] = static_cast<uint8_t>(a);
                if (b > 0xFFu) { res.u8[i]     = 0xFFu; state_.vscr |= 1u; } else res.u8[i]     = static_cast<uint8_t>(b);
            }
            vd = res;
            return true;
        }
        case 0x0CEu: { // VPKUWUS (pack u32 -> u16 sat)
            V128 res{};
            for (int i = 0; i < 4; ++i) {
                const uint32_t a = va.u32[i], b = vb.u32[i];
                if (a > 0xFFFFu) { res.u16[i + 4] = 0xFFFFu; state_.vscr |= 1u; } else res.u16[i + 4] = static_cast<uint16_t>(a);
                if (b > 0xFFFFu) { res.u16[i]     = 0xFFFFu; state_.vscr |= 1u; } else res.u16[i]     = static_cast<uint16_t>(b);
            }
            vd = res;
            return true;
        }
        case 0x18Eu: { // VPKSHSS (pack s16 -> s8 sat)
            V128 res{};
            for (int i = 0; i < 8; ++i) {
                const int16_t a = static_cast<int16_t>(va.u16[i]), b = static_cast<int16_t>(vb.u16[i]);
                if (a > 127) { res.u8[i + 8] = 0x7Fu; state_.vscr |= 1u; }
                else if (a < -128) { res.u8[i + 8] = 0x80u; state_.vscr |= 1u; }
                else res.u8[i + 8] = static_cast<uint8_t>(static_cast<int8_t>(a));
                if (b > 127) { res.u8[i] = 0x7Fu; state_.vscr |= 1u; }
                else if (b < -128) { res.u8[i] = 0x80u; state_.vscr |= 1u; }
                else res.u8[i] = static_cast<uint8_t>(static_cast<int8_t>(b));
            }
            vd = res;
            return true;
        }
        case 0x1CEu: { // VPKSWSS (pack s32 -> s16 sat)
            V128 res{};
            for (int i = 0; i < 4; ++i) {
                const int32_t a = static_cast<int32_t>(va.u32[i]), b = static_cast<int32_t>(vb.u32[i]);
                if (a > 32767) { res.u16[i + 4] = 0x7FFFu; state_.vscr |= 1u; }
                else if (a < -32768) { res.u16[i + 4] = 0x8000u; state_.vscr |= 1u; }
                else res.u16[i + 4] = static_cast<uint16_t>(static_cast<int16_t>(a));
                if (b > 32767) { res.u16[i] = 0x7FFFu; state_.vscr |= 1u; }
                else if (b < -32768) { res.u16[i] = 0x8000u; state_.vscr |= 1u; }
                else res.u16[i] = static_cast<uint16_t>(static_cast<int16_t>(b));
            }
            vd = res;
            return true;
        }
        case 0x20Eu: { // VUPKHSB (unpack high s8 -> s16)
            V128 res{};
            for (int i = 0; i < 8; ++i) res.u16[i] = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(vb.u8[i + 8])));
            vd = res;
            return true;
        }
        case 0x24Eu: { // VUPKHSH (unpack high s16 -> s32)
            V128 res{};
            for (int i = 0; i < 4; ++i) res.u32[i] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(vb.u16[i + 4])));
            vd = res;
            return true;
        }
        case 0x28Eu: { // VUPKLSB (unpack low s8 -> s16)
            V128 res{};
            for (int i = 0; i < 8; ++i) res.u16[i] = static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(vb.u8[i])));
            vd = res;
            return true;
        }
        case 0x2CEu: { // VUPKLSH (unpack low s16 -> s32)
            V128 res{};
            for (int i = 0; i < 4; ++i) res.u32[i] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(vb.u16[i])));
            vd = res;
            return true;
        }
        case 0x34Eu: { // VUPKHPX (unpack high RGB5551 pixel -> ARGB32)
            V128 res{};
            for (int i = 0; i < 4; ++i) {
                const uint16_t p = vb.u16[i + 4];
                res.u32[i] = ((p & 0x8000u) ? 0x01000000u : 0u) | ((p & 0x7C00u) << 6) | ((p & 0x03E0u) << 3) | (p & 0x001Fu);
            }
            vd = res;
            return true;
        }
        case 0x3CEu: { // VUPKLPX (unpack low RGB5551 pixel -> ARGB32)
            V128 res{};
            for (int i = 0; i < 4; ++i) {
                const uint16_t p = vb.u16[i];
                res.u32[i] = ((p & 0x8000u) ? 0x01000000u : 0u) | ((p & 0x7C00u) << 6) | ((p & 0x03E0u) << 3) | (p & 0x001Fu);
            }
            vd = res;
            return true;
        }
        case 0x00Eu: { // VPKUHUM (pack u16 -> u8 modulo)
            V128 res{};
            for (int i = 0; i < 8; ++i) {
                res.u8[i + 8] = static_cast<uint8_t>(va.u16[i]);
                res.u8[i]     = static_cast<uint8_t>(vb.u16[i]);
            }
            vd = res;
            return true;
        }
        case 0x04Eu: { // VPKUWUM (pack u32 -> u16 modulo)
            V128 res{};
            for (int i = 0; i < 4; ++i) {
                res.u16[i + 4] = static_cast<uint16_t>(va.u32[i]);
                res.u16[i]     = static_cast<uint16_t>(vb.u32[i]);
            }
            vd = res;
            return true;
        }
        case 0x10Eu: { // VPKSHUS (pack s16 -> u8 sat)
            V128 res{};
            for (int i = 0; i < 8; ++i) {
                const int16_t a = static_cast<int16_t>(va.u16[i]), b = static_cast<int16_t>(vb.u16[i]);
                if (a < 0) { res.u8[i + 8] = 0u; state_.vscr |= 1u; } else if (a > 255) { res.u8[i + 8] = 255u; state_.vscr |= 1u; } else res.u8[i + 8] = static_cast<uint8_t>(a);
                if (b < 0) { res.u8[i]     = 0u; state_.vscr |= 1u; } else if (b > 255) { res.u8[i]     = 255u; state_.vscr |= 1u; } else res.u8[i]     = static_cast<uint8_t>(b);
            }
            vd = res;
            return true;
        }
        case 0x14Eu: { // VPKSWUS (pack s32 -> u16 sat)
            V128 res{};
            for (int i = 0; i < 4; ++i) {
                const int32_t a = static_cast<int32_t>(va.u32[i]), b = static_cast<int32_t>(vb.u32[i]);
                if (a < 0) { res.u16[i + 4] = 0u; state_.vscr |= 1u; } else if (a > 65535) { res.u16[i + 4] = 65535u; state_.vscr |= 1u; } else res.u16[i + 4] = static_cast<uint16_t>(a);
                if (b < 0) { res.u16[i]     = 0u; state_.vscr |= 1u; } else if (b > 65535) { res.u16[i]     = 65535u; state_.vscr |= 1u; } else res.u16[i]     = static_cast<uint16_t>(b);
            }
            vd = res;
            return true;
        }
        case 0x30Eu: { // VPKPX (pack ARGB32 -> RGB5551)
            V128 res{};
            auto pack_px = [](uint32_t px) -> uint16_t {
                return static_cast<uint16_t>(((px >> 9) & 0x8000u) | ((px >> 6) & 0x7C00u) | ((px >> 3) & 0x03E0u) | (px & 0x001Fu));
            };
            for (int i = 0; i < 4; ++i) {
                res.u16[i + 4] = pack_px(va.u32[i]);
                res.u16[i]     = pack_px(vb.u32[i]);
            }
            vd = res;
            return true;
        }
        case 0x1C4u: { // VSL (vector shift left by 3-bit shift count in vb.u8[0])
            const uint32_t sh = vb.u8[0] & 7u;
            V128 res{};
            for (int i = 0; i < 16; ++i) {
                const uint8_t cur = static_cast<uint8_t>(va.u8[i] << sh);
                const uint8_t prv = (i > 0 && sh > 0) ? static_cast<uint8_t>(va.u8[i - 1] >> (8u - sh)) : 0u;
                res.u8[i] = static_cast<uint8_t>(cur | prv);
            }
            vd = res;
            return true;
        }
        case 0x2C4u: { // VSR (vector shift right by 3-bit shift count in vb.u8[0])
            const uint32_t sh = vb.u8[0] & 7u;
            V128 res{};
            for (int i = 0; i < 16; ++i) {
                const uint8_t cur = static_cast<uint8_t>(va.u8[i] >> sh);
                const uint8_t nxt = (i < 15 && sh > 0) ? static_cast<uint8_t>(va.u8[i + 1] << (8u - sh)) : 0u;
                res.u8[i] = static_cast<uint8_t>(cur | nxt);
            }
            vd = res;
            return true;
        }
        case 0x104u: { // VSLB
            for (int i = 0; i < 16; ++i) vd.u8[i] = static_cast<uint8_t>(va.u8[i] << (vb.u8[i] & 7u));
            return true;
        }
        case 0x144u: { // VSLH
            for (int i = 0; i < 8; ++i) vd.u16[i] = static_cast<uint16_t>(va.u16[i] << (vb.u16[i] & 15u));
            return true;
        }
        case 0x204u: { // VSRB
            for (int i = 0; i < 16; ++i) vd.u8[i] = static_cast<uint8_t>(va.u8[i] >> (vb.u8[i] & 7u));
            return true;
        }
        case 0x20Cu: { // VSPLTB (big-endian lane index insn.ra & 15)
            const uint8_t val = vb.u8[15u - (insn.ra & 15u)];
            for (int i = 0; i < 16; ++i) vd.u8[i] = val;
            return true;
        }
        case 0x244u: { // VSRH
            for (int i = 0; i < 8; ++i) vd.u16[i] = static_cast<uint16_t>(va.u16[i] >> (vb.u16[i] & 15u));
            return true;
        }
        case 0x24Cu: { // VSPLTH (big-endian lane index insn.ra & 7)
            const uint16_t val = vb.u16[7u - (insn.ra & 7u)];
            for (int i = 0; i < 8; ++i) vd.u16[i] = val;
            return true;
        }
        case 0x30Cu: { // VSPLTISB (5-bit signed imm in insn.ra)
            const int8_t simm = static_cast<int8_t>(static_cast<int32_t>(insn.ra << 27) >> 27);
            for (int i = 0; i < 16; ++i) vd.u8[i] = static_cast<uint8_t>(simm);
            return true;
        }
        case 0x34Cu: { // VSPLTISH (5-bit signed imm in insn.ra)
            const int16_t simm = static_cast<int16_t>(static_cast<int32_t>(insn.ra << 27) >> 27);
            for (int i = 0; i < 8; ++i) vd.u16[i] = static_cast<uint16_t>(simm);
            return true;
        }
        case 0x38Cu: { // VSPLTISW (5-bit signed imm in insn.ra)
            const int32_t simm = static_cast<int32_t>(insn.ra << 27) >> 27;
            for (int i = 0; i < 4; ++i) vd.u32[i] = static_cast<uint32_t>(simm);
            return true;
        }
        case 10u:   vmx_add_f32(vd, va, vb); return true; // VADDFP
        case 74u:   vmx_sub_f32(vd, va, vb); return true; // VSUBFP
        case 128u:  vmx_add_s32(vd, va, vb); return true; // VADDUWM (0x80, wrapping u32 add)
        case 512u: { // VADDUBS (0x200, saturating u8 add)
            for (int i = 0; i < 16; ++i) {
                const uint32_t sum = static_cast<uint32_t>(va.u8[i]) + vb.u8[i];
                if (sum > 0xFFu) { vd.u8[i] = 0xFFu; state_.vscr |= 1u; }
                else { vd.u8[i] = static_cast<uint8_t>(sum); }
            }
            return true;
        }
        case 576u: { // VADDUHS (0x240, saturating u16 add)
            for (int i = 0; i < 8; ++i) {
                const uint32_t sum = static_cast<uint32_t>(va.u16[i]) + vb.u16[i];
                if (sum > 0xFFFFu) { vd.u16[i] = 0xFFFFu; state_.vscr |= 1u; }
                else { vd.u16[i] = static_cast<uint16_t>(sum); }
            }
            return true;
        }
        case 640u: { // VADDUWS (0x280, saturating u32 add)
            for (int i = 0; i < 4; ++i) {
                const uint64_t sum = static_cast<uint64_t>(va.u32[i]) + vb.u32[i];
                if (sum > 0xFFFFFFFFull) { vd.u32[i] = 0xFFFFFFFFu; state_.vscr |= 1u; }
                else { vd.u32[i] = static_cast<uint32_t>(sum); }
            }
            return true;
        }
        case 768u: { // VADDSBS (0x300, saturating s8 add)
            for (int i = 0; i < 16; ++i) {
                const int32_t sum = static_cast<int32_t>(static_cast<int8_t>(va.u8[i])) + static_cast<int8_t>(vb.u8[i]);
                if (sum > 127) { vd.u8[i] = 0x7Fu; state_.vscr |= 1u; }
                else if (sum < -128) { vd.u8[i] = 0x80u; state_.vscr |= 1u; }
                else { vd.u8[i] = static_cast<uint8_t>(static_cast<int8_t>(sum)); }
            }
            return true;
        }
        case 832u: { // VADDSHS (0x340, saturating s16 add)
            for (int i = 0; i < 8; ++i) {
                const int32_t sum = static_cast<int32_t>(static_cast<int16_t>(va.u16[i])) + static_cast<int16_t>(vb.u16[i]);
                if (sum > 32767) { vd.u16[i] = 0x7FFFu; state_.vscr |= 1u; }
                else if (sum < -32768) { vd.u16[i] = 0x8000u; state_.vscr |= 1u; }
                else { vd.u16[i] = static_cast<uint16_t>(static_cast<int16_t>(sum)); }
            }
            return true;
        }
        case 896u: { // VADDSWS (0x380, saturating s32 add)
            for (int i = 0; i < 4; ++i) {
                const int64_t sum = static_cast<int64_t>(static_cast<int32_t>(va.u32[i])) + static_cast<int32_t>(vb.u32[i]);
                if (sum > INT32_MAX) { vd.u32[i] = static_cast<uint32_t>(INT32_MAX); state_.vscr |= 1u; }
                else if (sum < INT32_MIN) { vd.u32[i] = static_cast<uint32_t>(INT32_MIN); state_.vscr |= 1u; }
                else { vd.u32[i] = static_cast<uint32_t>(static_cast<int32_t>(sum)); }
            }
            return true;
        }
        case 1540u: { // MFVSCR (0x604)
            vd.u64[0] = state_.vscr & 0x00010001u;
            vd.u64[1] = 0u;
            return true;
        }
        case 1604u: { // MTVSCR (0x644)
            state_.vscr = vb.u32[0] & 0x00010001u;
            return true;
        }
        case 1664u: { // VSUBUWS (0x680, saturating u32 sub)
            for (int i = 0; i < 4; ++i) {
                if (va.u32[i] < vb.u32[i]) { vd.u32[i] = 0u; state_.vscr |= 1u; }
                else { vd.u32[i] = va.u32[i] - vb.u32[i]; }
            }
            return true;
        }
        case 1920u: { // VSUBSWS (0x780, saturating s32 sub)
            for (int i = 0; i < 4; ++i) {
                const int64_t diff = static_cast<int64_t>(static_cast<int32_t>(va.u32[i])) - static_cast<int32_t>(vb.u32[i]);
                if (diff > INT32_MAX) { vd.u32[i] = static_cast<uint32_t>(INT32_MAX); state_.vscr |= 1u; }
                else if (diff < INT32_MIN) { vd.u32[i] = static_cast<uint32_t>(INT32_MIN); state_.vscr |= 1u; }
                else { vd.u32[i] = static_cast<uint32_t>(static_cast<int32_t>(diff)); }
            }
            return true;
        }
        case 0x002u: for (int i = 0; i < 16; ++i) vd.u8[i]  = va.u8[i]  > vb.u8[i]  ? va.u8[i]  : vb.u8[i];  return true; // VMAXUB
        case 0x042u: for (int i = 0; i < 8;  ++i) vd.u16[i] = va.u16[i] > vb.u16[i] ? va.u16[i] : vb.u16[i]; return true; // VMAXUH
        case 0x082u: for (int i = 0; i < 4;  ++i) vd.u32[i] = va.u32[i] > vb.u32[i] ? va.u32[i] : vb.u32[i]; return true; // VMAXUW
        case 0x102u: for (int i = 0; i < 16; ++i) vd.u8[i]  = static_cast<int8_t>(va.u8[i])   > static_cast<int8_t>(vb.u8[i])   ? va.u8[i]  : vb.u8[i];  return true; // VMAXSB
        case 0x142u: for (int i = 0; i < 8;  ++i) vd.u16[i] = static_cast<int16_t>(va.u16[i]) > static_cast<int16_t>(vb.u16[i]) ? va.u16[i] : vb.u16[i]; return true; // VMAXSH
        case 0x182u: for (int i = 0; i < 4;  ++i) vd.u32[i] = static_cast<int32_t>(va.u32[i]) > static_cast<int32_t>(vb.u32[i]) ? va.u32[i] : vb.u32[i]; return true; // VMAXSW
        case 0x202u: for (int i = 0; i < 16; ++i) vd.u8[i]  = va.u8[i]  < vb.u8[i]  ? va.u8[i]  : vb.u8[i];  return true; // VMINUB
        case 0x242u: for (int i = 0; i < 8;  ++i) vd.u16[i] = va.u16[i] < vb.u16[i] ? va.u16[i] : vb.u16[i]; return true; // VMINUH
        case 0x282u: for (int i = 0; i < 4;  ++i) vd.u32[i] = va.u32[i] < vb.u32[i] ? va.u32[i] : vb.u32[i]; return true; // VMINUW
        case 0x302u: for (int i = 0; i < 16; ++i) vd.u8[i]  = static_cast<int8_t>(va.u8[i])   < static_cast<int8_t>(vb.u8[i])   ? va.u8[i]  : vb.u8[i];  return true; // VMINSB
        case 0x342u: for (int i = 0; i < 8;  ++i) vd.u16[i] = static_cast<int16_t>(va.u16[i]) < static_cast<int16_t>(vb.u16[i]) ? va.u16[i] : vb.u16[i]; return true; // VMINSH
        case 0x382u: for (int i = 0; i < 4;  ++i) vd.u32[i] = static_cast<int32_t>(va.u32[i]) < static_cast<int32_t>(vb.u32[i]) ? va.u32[i] : vb.u32[i]; return true; // VMINSW
        case 0x600u: { // VSUBUBS (saturating u8 sub)
            for (int i = 0; i < 16; ++i) {
                if (va.u8[i] < vb.u8[i]) { vd.u8[i] = 0u; state_.vscr |= 1u; }
                else { vd.u8[i] = static_cast<uint8_t>(va.u8[i] - vb.u8[i]); }
            }
            return true;
        }
        case 0x640u: { // VSUBUHS (saturating u16 sub)
            for (int i = 0; i < 8; ++i) {
                if (va.u16[i] < vb.u16[i]) { vd.u16[i] = 0u; state_.vscr |= 1u; }
                else { vd.u16[i] = static_cast<uint16_t>(va.u16[i] - vb.u16[i]); }
            }
            return true;
        }
        case 0x700u: { // VSUBSBS (saturating s8 sub)
            for (int i = 0; i < 16; ++i) {
                const int32_t diff = static_cast<int32_t>(static_cast<int8_t>(va.u8[i])) - static_cast<int8_t>(vb.u8[i]);
                if (diff > 127) { vd.u8[i] = 0x7Fu; state_.vscr |= 1u; }
                else if (diff < -128) { vd.u8[i] = 0x80u; state_.vscr |= 1u; }
                else { vd.u8[i] = static_cast<uint8_t>(static_cast<int8_t>(diff)); }
            }
            return true;
        }
        case 0x740u: { // VSUBSHS (saturating s16 sub)
            for (int i = 0; i < 8; ++i) {
                const int32_t diff = static_cast<int32_t>(static_cast<int16_t>(va.u16[i])) - static_cast<int16_t>(vb.u16[i]);
                if (diff > 32767) { vd.u16[i] = 0x7FFFu; state_.vscr |= 1u; }
                else if (diff < -32768) { vd.u16[i] = 0x8000u; state_.vscr |= 1u; }
                else { vd.u16[i] = static_cast<uint16_t>(static_cast<int16_t>(diff)); }
            }
            return true;
        }
        case 0x000u: for (int i = 0; i < 16; ++i) vd.u8[i]  = static_cast<uint8_t>(va.u8[i] + vb.u8[i]);  return true; // VADDUBM
        case 0x040u: for (int i = 0; i < 8;  ++i) vd.u16[i] = static_cast<uint16_t>(va.u16[i] + vb.u16[i]); return true; // VADDUHM
        case 0x400u: for (int i = 0; i < 16; ++i) vd.u8[i]  = static_cast<uint8_t>(va.u8[i] - vb.u8[i]);  return true; // VSUBUBM
        case 0x440u: for (int i = 0; i < 8;  ++i) vd.u16[i] = static_cast<uint16_t>(va.u16[i] - vb.u16[i]); return true; // VSUBUHM
        case 0x480u: for (int i = 0; i < 4;  ++i) vd.u32[i] = va.u32[i] - vb.u32[i]; return true; // VSUBUWM
        case 0x00Cu: { // VMRGHB
            V128 res{};
            for (int i = 0; i < 8; ++i) { res.u8[i * 2 + 1] = va.u8[i + 8]; res.u8[i * 2] = vb.u8[i + 8]; }
            vd = res;
            return true;
        }
        case 0x04Cu: { // VMRGHH
            V128 res{};
            for (int i = 0; i < 4; ++i) { res.u16[i * 2 + 1] = va.u16[i + 4]; res.u16[i * 2] = vb.u16[i + 4]; }
            vd = res;
            return true;
        }
        case 0x08Cu: { // VMRGHW
            V128 res{};
            for (int i = 0; i < 2; ++i) { res.u32[i * 2 + 1] = va.u32[i + 2]; res.u32[i * 2] = vb.u32[i + 2]; }
            vd = res;
            return true;
        }
        case 0x10Cu: { // VMRGLB
            V128 res{};
            for (int i = 0; i < 8; ++i) { res.u8[i * 2 + 1] = va.u8[i]; res.u8[i * 2] = vb.u8[i]; }
            vd = res;
            return true;
        }
        case 0x14Cu: { // VMRGLH
            V128 res{};
            for (int i = 0; i < 4; ++i) { res.u16[i * 2 + 1] = va.u16[i]; res.u16[i * 2] = vb.u16[i]; }
            vd = res;
            return true;
        }
        case 0x18Cu: { // VMRGLW
            V128 res{};
            for (int i = 0; i < 2; ++i) { res.u32[i * 2 + 1] = va.u32[i]; res.u32[i * 2] = vb.u32[i]; }
            vd = res;
            return true;
        }
        case 388u: { // VSLW
            for (int i = 0; i < 4; ++i) vd.u32[i] = va.u32[i] << (vb.u32[i] & 31u);
            return true;
        }
        case 652u: { // VSPLTW
            const uint32_t lane = insn.ra & 3u;
            const uint32_t val = vb.u32[lane];
            for (int i = 0; i < 4; ++i) vd.u32[i] = val;
            return true;
        }
        case 0x284u: { // VSRW (verified upstream PPUOpcodes.h: 0x284, was 0x2C4)
            for (int i = 0; i < 4; ++i) vd.u32[i] = va.u32[i] >> (vb.u32[i] & 31u);
            return true;
        }
        case 710u: { // VCMPGTFP
            for (int i = 0; i < 4; ++i) vd.u32[i] = (va.f32[i] > vb.f32[i]) ? 0xFFFFFFFFu : 0u;
            return true;
        }
        case 1028u: vmx_and(vd, va, vb);     return true; // VAND
        case 1034u: { // VMAXFP
#if defined(__wasm_simd128__)
            wasm_v128_store(vd.f32, wasm_f32x4_max(wasm_v128_load(va.f32), wasm_v128_load(vb.f32)));
#else
            for (int i = 0; i < 4; ++i) vd.f32[i] = va.f32[i] > vb.f32[i] ? va.f32[i] : vb.f32[i];
#endif
            return true;
        }
        case 1092u: { // VANDC
            for (int i = 0; i < 4; ++i) vd.u32[i] = va.u32[i] & ~vb.u32[i];
            return true;
        }
        case 1098u: { // VMINFP
#if defined(__wasm_simd128__)
            wasm_v128_store(vd.f32, wasm_f32x4_min(wasm_v128_load(va.f32), wasm_v128_load(vb.f32)));
#else
            for (int i = 0; i < 4; ++i) vd.f32[i] = va.f32[i] < vb.f32[i] ? va.f32[i] : vb.f32[i];
#endif
            return true;
        }
        case 1156u: vmx_or(vd, va, vb);      return true; // VOR
        case 1220u: vmx_xor(vd, va, vb);     return true; // VXOR
        case 1284u: { // VNOR
            for (int i = 0; i < 4; ++i) vd.u32[i] = ~(va.u32[i] | vb.u32[i]);
            return true;
        }
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::ExecOpcode19(const PpuDecodedInsn& insn) {
    auto get_cr_bit = [this](uint32_t bit) -> uint32_t {
        return (state_.cr >> (31u - (bit & 31u))) & 1u;
    };
    auto set_cr_bit = [this](uint32_t bit, uint32_t val) {
        const uint32_t shift = 31u - (bit & 31u);
        state_.cr = (state_.cr & ~(1u << shift)) | ((val & 1u) << shift);
    };

    switch (insn.xo) {
        case 0u: { // MCRF
            const uint32_t bf = (insn.rd >> 2) & 7u;
            const uint32_t bfa = (insn.ra >> 2) & 7u;
            const uint32_t src_shift = (7u - bfa) * 4u;
            const uint32_t dst_shift = (7u - bf) * 4u;
            const uint32_t field = (state_.cr >> src_shift) & 0xFu;
            state_.cr = (state_.cr & ~(0xFu << dst_shift)) | (field << dst_shift);
            return true;
        }
        case 33u:  set_cr_bit(insn.rd, ~(get_cr_bit(insn.ra) | get_cr_bit(insn.rb))); return true; // CRNOR
        case 129u: set_cr_bit(insn.rd, get_cr_bit(insn.ra) & ~get_cr_bit(insn.rb)); return true; // CRANDC
        case 193u: set_cr_bit(insn.rd, get_cr_bit(insn.ra) ^ get_cr_bit(insn.rb)); return true; // CRXOR
        case 225u: set_cr_bit(insn.rd, ~(get_cr_bit(insn.ra) & get_cr_bit(insn.rb))); return true; // CRNAND
        case 257u: set_cr_bit(insn.rd, get_cr_bit(insn.ra) & get_cr_bit(insn.rb)); return true; // CRAND
        case 289u: set_cr_bit(insn.rd, ~(get_cr_bit(insn.ra) ^ get_cr_bit(insn.rb))); return true; // CREQV
        case 417u: set_cr_bit(insn.rd, get_cr_bit(insn.ra) | ~get_cr_bit(insn.rb)); return true; // CRORC
        case 449u: set_cr_bit(insn.rd, get_cr_bit(insn.ra) | get_cr_bit(insn.rb)); return true; // CROR
        case 16u: { // BCLR / BLR
            const uint32_t bo = insn.rd;
            const uint32_t bi = insn.ra;
            bool ctr_ok = true;
            if (!(bo & 0x4u)) {
                state_.ctr--;
                ctr_ok = (bo & 0x2u) ? (state_.ctr == 0) : (state_.ctr != 0);
            }
            const uint32_t cr_bit = get_cr_bit(bi);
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
            const uint32_t cr_bit = get_cr_bit(bi);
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

bool PpuInterpreter::ExecOpcode30(const PpuDecodedInsn& insn) {
    const uint32_t raw = insn.raw;
    const uint32_t rs = insn.rd;
    const uint32_t ra = insn.ra;
    const uint32_t sh = ((raw >> 11) & 0x1Fu) | (((raw >> 1) & 1u) << 5);
    const uint32_t mb = ((raw >> 6) & 0x1Fu) | (((raw >> 5) & 1u) << 5);
    const uint32_t xo = (raw >> 2) & 0x7u;
    const bool rc = (raw & 1u) != 0;

    switch (xo) {
        case 0u: { // RLDICL
            const uint64_t r = rotl64(state_.gpr[rs], sh);
            state_.gpr[ra] = r & mask64_left(mb);
            if (rc) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[ra]));
            return true;
        }
        case 1u: { // RLDICR
            const uint64_t r = rotl64(state_.gpr[rs], sh);
            state_.gpr[ra] = r & mask64_right(mb);
            if (rc) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[ra]));
            return true;
        }
        case 2u: { // RLDIC
            const uint64_t r = rotl64(state_.gpr[rs], sh);
            state_.gpr[ra] = r & mask64_left(mb) & mask64_right(63u - sh);
            if (rc) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[ra]));
            return true;
        }
        case 3u: { // RLDIMI
            const uint64_t r = rotl64(state_.gpr[rs], sh);
            const uint64_t m = mask64_left(mb) & mask64_right(63u - sh);
            state_.gpr[ra] = (r & m) | (state_.gpr[ra] & ~m);
            if (rc) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[ra]));
            return true;
        }
        default: {
            const uint32_t xo4 = (raw >> 1) & 0xFu;
            if (xo4 == 8u) { // RLDCL
                const uint64_t r = rotl64(state_.gpr[rs], static_cast<uint32_t>(state_.gpr[insn.rb] & 63u));
                state_.gpr[ra] = r & mask64_left(mb);
                if (rc) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[ra]));
                return true;
            }
            if (xo4 == 9u) { // RLDCR
                const uint64_t r = rotl64(state_.gpr[rs], static_cast<uint32_t>(state_.gpr[insn.rb] & 63u));
                state_.gpr[ra] = r & mask64_right(mb);
                if (rc) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[ra]));
                return true;
            }
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = raw;
            return false;
        }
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
                case 1u:   state_.gpr[insn.rd] = state_.xer; return true;
                case 8u:   state_.gpr[insn.rd] = state_.lr;  return true;
                case 9u:   state_.gpr[insn.rd] = state_.ctr; return true;
                case 256u: state_.gpr[insn.rd] = state_.vrsave; return true;
                case 268u: state_.gpr[insn.rd] = state_.executed_instructions; return true;
                case 269u: state_.gpr[insn.rd] = state_.executed_instructions >> 32; return true;
                case 287u: state_.gpr[insn.rd] = 0x00700501ULL; return true; // PVR (Cell Broadband Engine PPU)
                default:
                    state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
                    state_.trap_info = insn.raw;
                    return false;
            }
        }
        case 371u: { // MFTB (PowerPC 64-bit timebase read)
            const uint32_t tbr = ((insn.rb & 0x1Fu) << 5) | (insn.ra & 0x1Fu);
            if (tbr == 268u) {
                state_.gpr[insn.rd] = state_.executed_instructions;
                return true;
            }
            if (tbr == 269u) {
                state_.gpr[insn.rd] = state_.executed_instructions >> 32;
                return true;
            }
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
        }
        case 598u: // SYNC / LWSYNC / PTESYNC
        case 854u: // EIEIO
            std::atomic_thread_fence(std::memory_order_seq_cst);
            return true;
        case 467u: { // MTSPR
            const uint32_t spr = ((insn.rb & 0x1Fu) << 5) | (insn.ra & 0x1Fu);
            switch (spr) {
                case 1u:   state_.xer = static_cast<uint32_t>(state_.gpr[insn.rd]); return true;
                case 8u:   state_.lr  = state_.gpr[insn.rd]; return true;
                case 9u:   state_.ctr = state_.gpr[insn.rd]; return true;
                case 256u: state_.vrsave = static_cast<uint32_t>(state_.gpr[insn.rd]); return true;
                default:
                    state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
                    state_.trap_info = insn.raw;
                    return false;
            }
        }
        case 19u: { // MFCR / MFOCRF
            if ((insn.raw >> 20) & 1u) {
                const uint32_t fxm = (insn.raw >> 12) & 0xFFu;
                uint32_t mask = 0;
                for (int i = 0; i < 8; ++i) {
                    if (fxm & (1u << i)) mask |= (0xFu << (i * 4));
                }
                state_.gpr[insn.rd] = state_.cr & mask;
            } else {
                state_.gpr[insn.rd] = state_.cr;
            }
            return true;
        }
        case 20u: { // LWARX (atomic load-word and reserve)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = v;
            state_.reservation_valid = true;
            state_.reservation_addr = addr & ~127u;
            state_.reservation_epoch = ResEpochSlot(addr).load(std::memory_order_acquire);
            return true;
        }
        case 21u: { // LDX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint64_t v = 0;
            if (!ReadBe64(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = v;
            return true;
        }
        case 26u: { // CNTLZW
            const uint32_t v = static_cast<uint32_t>(state_.gpr[insn.rd]);
            state_.gpr[insn.ra] = v ? static_cast<uint64_t>(__builtin_clz(v)) : 32ULL;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 27u: { // SLD
            const uint32_t sh = static_cast<uint32_t>(state_.gpr[insn.rb] & 0x7Fu);
            state_.gpr[insn.ra] = (sh >= 64u) ? 0ULL : (state_.gpr[insn.rd] << sh);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 58u: { // CNTLZD
            const uint64_t v = state_.gpr[insn.rd];
            state_.gpr[insn.ra] = v ? static_cast<uint64_t>(__builtin_clzll(v)) : 64ULL;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 60u: { // ANDC
            state_.gpr[insn.ra] = state_.gpr[insn.rd] & ~state_.gpr[insn.rb];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 84u: { // LDARX (atomic load-doubleword and reserve)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint64_t v = 0;
            if (!ReadBe64(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = v;
            state_.reservation_valid = true;
            state_.reservation_addr = addr & ~127u;
            state_.reservation_epoch = ResEpochSlot(addr).load(std::memory_order_acquire);
            return true;
        }
        case 87u: { // LBZX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = memory_[addr];
            return true;
        }
        case 124u: { // NOR
            state_.gpr[insn.ra] = ~(state_.gpr[insn.rd] | state_.gpr[insn.rb]);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 144u: { // MTCRF
            const uint32_t fxm = (insn.raw >> 12) & 0xFFu;
            uint32_t mask = 0;
            for (int i = 0; i < 8; ++i) {
                if (fxm & (1u << i)) mask |= (0xFu << (i * 4));
            }
            state_.cr = (state_.cr & ~mask) | (static_cast<uint32_t>(state_.gpr[insn.rd]) & mask);
            return true;
        }
        case 149u: { // STDX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (!WriteBe64(addr, state_.gpr[insn.rd])) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            return true;
        }
        case 150u: { // STWCX. (atomic store-word conditional)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t cr0 = (state_.xer & 0x80000000u) ? 0x1u : 0x0u;
            uint64_t expected_epoch = state_.reservation_epoch;
            if (state_.reservation_valid && state_.reservation_addr == (addr & ~127u) &&
                ResEpochSlot(addr).compare_exchange_strong(expected_epoch, expected_epoch + 1ULL,
                                                           std::memory_order_acq_rel)) {
                if (!WriteBe32(addr, static_cast<uint32_t>(state_.gpr[insn.rd]))) {
                    state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false;
                }
                cr0 |= 0x2u; // EQ = 1 (store succeeded)
            }
            state_.reservation_valid = false;
            state_.cr = (state_.cr & 0x0FFFFFFFu) | (cr0 << 28);
            return true;
        }
        case 214u: { // STDCX. (atomic store-doubleword conditional)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t cr0 = (state_.xer & 0x80000000u) ? 0x1u : 0x0u;
            uint64_t expected_epoch = state_.reservation_epoch;
            if (state_.reservation_valid && state_.reservation_addr == (addr & ~127u) &&
                ResEpochSlot(addr).compare_exchange_strong(expected_epoch, expected_epoch + 1ULL,
                                                           std::memory_order_acq_rel)) {
                if (!WriteBe64(addr, state_.gpr[insn.rd])) {
                    state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false;
                }
                cr0 |= 0x2u;
            }
            state_.reservation_valid = false;
            state_.cr = (state_.cr & 0x0FFFFFFFu) | (cr0 << 28);
            return true;
        }
        case 215u: { // STBX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            memory_[addr] = static_cast<uint8_t>(state_.gpr[insn.rd] & 0xFFu);
            return true;
        }
        case 279u: { // LHZX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = read_be16(MemPtr() + addr);
            return true;
        }
        case 284u: { // EQV
            state_.gpr[insn.ra] = ~(state_.gpr[insn.rd] ^ state_.gpr[insn.rb]);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 343u: { // LHAX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(read_be16(MemPtr() + addr))));
            return true;
        }
        case 407u: { // STHX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be16(MemPtr() + addr, static_cast<uint16_t>(state_.gpr[insn.rd] & 0xFFFFu));
            return true;
        }
        case 412u: { // ORC
            state_.gpr[insn.ra] = state_.gpr[insn.rd] | ~state_.gpr[insn.rb];
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 476u: { // NAND
            state_.gpr[insn.ra] = ~(state_.gpr[insn.rd] & state_.gpr[insn.rb]);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 534u: { // LWBRX (byte-reversed 32-bit load)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = bswap32(v);
            return true;
        }
        case 539u: { // SRD
            const uint32_t sh = static_cast<uint32_t>(state_.gpr[insn.rb] & 0x7Fu);
            state_.gpr[insn.ra] = (sh >= 64u) ? 0ULL : (state_.gpr[insn.rd] >> sh);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 662u: { // STWBRX (byte-reversed 32-bit store)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (!WriteBe32(addr, bswap32(static_cast<uint32_t>(state_.gpr[insn.rd])))) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            return true;
        }
        case 790u: { // LHBRX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = bswap16(read_be16(MemPtr() + addr));
            return true;
        }
        case 792u: { // SRAW
            const int32_t s = static_cast<int32_t>(state_.gpr[insn.rd]);
            const uint32_t sh = static_cast<uint32_t>(state_.gpr[insn.rb] & 0x3Fu);
            const int32_t r = (sh >= 32u) ? (s < 0 ? -1 : 0) : (s >> sh);
            const bool ca = (s < 0) && (sh > 0) && (sh >= 32u || (static_cast<uint32_t>(s) & ((1u << sh) - 1u)) != 0u);
            state_.xer = ca ? (state_.xer | 0x20000000u) : (state_.xer & ~0x20000000u);
            state_.gpr[insn.ra] = static_cast<uint64_t>(static_cast<int64_t>(r));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 794u: { // SRAD
            const int64_t s = static_cast<int64_t>(state_.gpr[insn.rd]);
            const uint32_t sh = static_cast<uint32_t>(state_.gpr[insn.rb] & 0x7Fu);
            const int64_t r = (sh >= 64u) ? (s < 0 ? -1 : 0) : (s >> sh);
            const bool ca = (s < 0) && (sh > 0) && (sh >= 64u || (static_cast<uint64_t>(s) & ((1ULL << sh) - 1ULL)) != 0ULL);
            state_.xer = ca ? (state_.xer | 0x20000000u) : (state_.xer & ~0x20000000u);
            state_.gpr[insn.ra] = static_cast<uint64_t>(r);
            if (insn.rc_bit) UpdateCr0Signed(r);
            return true;
        }
        case 824u: { // SRAWI
            const int32_t s = static_cast<int32_t>(state_.gpr[insn.rd]);
            const uint32_t sh = insn.rb;
            const int32_t r = s >> sh;
            const bool ca = (s < 0) && (sh > 0) && ((static_cast<uint32_t>(s) & ((1u << sh) - 1u)) != 0u);
            state_.xer = ca ? (state_.xer | 0x20000000u) : (state_.xer & ~0x20000000u);
            state_.gpr[insn.ra] = static_cast<uint64_t>(static_cast<int64_t>(r));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 826u:
        case 827u: { // SRADI (xo9=413, bit 1 = sh[5])
            const int64_t s = static_cast<int64_t>(state_.gpr[insn.rd]);
            const uint32_t sh = insn.rb | (((insn.raw >> 1) & 1u) << 5);
            const int64_t r = (sh == 0u) ? s : (s >> sh);
            const bool ca = (s < 0) && (sh > 0u) && ((static_cast<uint64_t>(s) & ((1ULL << sh) - 1ULL)) != 0ULL);
            state_.xer = ca ? (state_.xer | 0x20000000u) : (state_.xer & ~0x20000000u);
            state_.gpr[insn.ra] = static_cast<uint64_t>(r);
            if (insn.rc_bit) UpdateCr0Signed(r);
            return true;
        }
        case 918u: { // STHBRX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be16(MemPtr() + addr, bswap16(static_cast<uint16_t>(state_.gpr[insn.rd] & 0xFFFFu)));
            return true;
        }
        case 922u: { // EXTSH
            state_.gpr[insn.ra] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(state_.gpr[insn.rd])));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 954u: { // EXTSB
            state_.gpr[insn.ra] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(state_.gpr[insn.rd])));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 986u: { // EXTSW
            state_.gpr[insn.ra] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(state_.gpr[insn.rd])));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            return true;
        }
        case 4u: { // TW
            const uint32_t to = insn.rd;
            const uint32_t a = static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t b = static_cast<uint32_t>(state_.gpr[insn.rb]);
            const int32_t sa = static_cast<int32_t>(a);
            const int32_t sb = static_cast<int32_t>(b);
            const bool cond = ((to & 0x10u) && sa < sb) ||
                              ((to & 0x08u) && sa > sb) ||
                              ((to & 0x04u) && a == b) ||
                              ((to & 0x02u) && a < b) ||
                              ((to & 0x01u) && a > b);
            if (cond) {
                state_.trap_reason = PpuTrapReason::TrapInstruction;
                state_.trap_info = insn.raw;
                return false;
            }
            return true;
        }
        case 68u: { // TD
            const uint32_t to = insn.rd;
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const int64_t sa = static_cast<int64_t>(a);
            const int64_t sb = static_cast<int64_t>(b);
            const bool cond = ((to & 0x10u) && sa < sb) ||
                              ((to & 0x08u) && sa > sb) ||
                              ((to & 0x04u) && a == b) ||
                              ((to & 0x02u) && a < b) ||
                              ((to & 0x01u) && a > b);
            if (cond) {
                state_.trap_reason = PpuTrapReason::TrapInstruction;
                state_.trap_info = insn.raw;
                return false;
            }
            return true;
        }
        case 53u: { // LDUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint64_t v = 0;
            if (!ReadBe64(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = v;
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 55u: { // LWZUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = v;
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 119u: { // LBZUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = MemPtr()[addr];
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 181u: { // STDUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (!WriteBe64(addr, state_.gpr[insn.rd])) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 183u: { // STWUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (!WriteBe32(addr, static_cast<uint32_t>(state_.gpr[insn.rd]))) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 247u: { // STBUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            MemPtr()[addr] = static_cast<uint8_t>(state_.gpr[insn.rd] & 0xFFu);
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 311u: { // LHZUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2u > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = read_be16(MemPtr() + addr);
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 341u: { // LWAX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v)));
            return true;
        }
        case 373u: { // LWAUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v)));
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 375u: { // LHAUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2u > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(read_be16(MemPtr() + addr))));
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 439u: { // STHUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 2u > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be16(MemPtr() + addr, static_cast<uint16_t>(state_.gpr[insn.rd] & 0xFFFFu));
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 1014u: { // DCBZ (zero 128-byte aligned Cell BE cache line)
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = (base + static_cast<uint32_t>(state_.gpr[insn.rb])) & ~127u;
            if (static_cast<uint64_t>(addr) + 128u > memory_.size()) {
                state_.trap_reason = PpuTrapReason::MemoryFault;
                state_.trap_info = addr;
                return false;
            }
            std::memset(memory_.data() + addr, 0, 128u);
            return true;
        }
        case 54u:  // DCBST (cache store hint)
        case 86u:  // DCBF  (cache flush hint)
        case 246u: // DCBTST (data cache block touch for store)
        case 278u: // DCBT  (data cache block touch)
        case 982u: // ICBI  (instruction cache block invalidate)
            return true;
        case 855u: { // LFIWAX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            const uint64_t ext = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v)));
            std::memcpy(&state_.fpr[insn.rd], &ext, sizeof(ext));
            return true;
        }
        case 983u: { // STFIWX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            uint64_t bits = 0;
            std::memcpy(&bits, &state_.fpr[insn.rd], sizeof(bits));
            if (!WriteBe32(addr, static_cast<uint32_t>(bits & 0xFFFFFFFFu))) {
                state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false;
            }
            return true;
        }
        case 535u: { // LFSX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.fpr[insn.rd] = static_cast<double>(read_be_f32(MemPtr() + addr));
            return true;
        }
        case 567u: { // LFSUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.fpr[insn.rd] = static_cast<double>(read_be_f32(MemPtr() + addr));
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 599u: { // LFDX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.fpr[insn.rd] = read_be_f64(MemPtr() + addr);
            return true;
        }
        case 631u: { // LFDUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            state_.fpr[insn.rd] = read_be_f64(MemPtr() + addr);
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 663u: { // STFSX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be_f32(MemPtr() + addr, static_cast<float>(state_.fpr[insn.rd]));
            return true;
        }
        case 695u: { // STFSUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be_f32(MemPtr() + addr, static_cast<float>(state_.fpr[insn.rd]));
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 727u: { // STFDX
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be_f64(MemPtr() + addr, state_.fpr[insn.rd]);
            return true;
        }
        case 759u: { // STFDUX
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(state_.gpr[insn.rb]);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; return false; }
            write_be_f64(MemPtr() + addr, state_.fpr[insn.rd]);
            state_.gpr[insn.ra] = addr;
            return true;
        }
        case 83u: { // MFMSR (user-mode baseline MSR snapshot)
            state_.gpr[insn.rd] = 0x8000000000000000ULL | 0x000000000000D032ULL;
            return true;
        }
        case 146u: // MTMSR
        case 178u: // MTMSRD (no-op in user-mode HLE interpreter)
            return true;
        case 597u: { // LSWI (load string word immediate)
            uint32_t addr = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            uint32_t n = (insn.rb == 0) ? 32u : insn.rb;
            uint32_t r = insn.rd;
            uint32_t byte_idx = 0;
            uint32_t word = 0;
            while (n > 0) {
                if (addr >= memory_.size()) {
                    state_.trap_reason = PpuTrapReason::MemoryFault;
                    state_.trap_info = addr;
                    return false;
                }
                word |= static_cast<uint32_t>(memory_[addr++]) << (24u - byte_idx * 8u);
                ++byte_idx;
                --n;
                if (byte_idx == 4u || n == 0u) {
                    state_.gpr[r] = word;
                    r = (r + 1u) & 31u;
                    byte_idx = 0;
                    word = 0;
                }
            }
            return true;
        }
        case 725u: { // STSWI (store string word immediate)
            uint32_t addr = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            uint32_t n = (insn.rb == 0) ? 32u : insn.rb;
            uint32_t r = insn.rd;
            uint32_t byte_idx = 0;
            while (n > 0) {
                if (addr >= memory_.size()) {
                    state_.trap_reason = PpuTrapReason::MemoryFault;
                    state_.trap_info = addr;
                    return false;
                }
                const uint32_t word = static_cast<uint32_t>(state_.gpr[r]);
                memory_[addr++] = static_cast<uint8_t>((word >> (24u - byte_idx * 8u)) & 0xFFu);
                ++byte_idx;
                --n;
                if (byte_idx == 4u) {
                    r = (r + 1u) & 31u;
                    byte_idx = 0;
                }
            }
            return true;
        }
        default:
            break;
    }

    const bool oe = (insn.raw & (1u << 10)) != 0;
    auto set_ov = [&](bool overflow) {
        if (overflow) state_.xer |= 0xC0000000u; // OV | SO
        else state_.xer &= ~0x40000000u;         // clear OV, keep SO sticky
    };

    switch (xo9) {
        case 8u: { // SUBFC / SUBFCO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const uint64_t r = b - a;
            state_.gpr[insn.rd] = r;
            if (b >= a) state_.xer |= 0x20000000u; else state_.xer &= ~0x20000000u;
            if (oe) set_ov(static_cast<int64_t>((b ^ r) & (~a ^ r)) < 0);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 9u: { // MULHDU (unsigned 64x64 -> high 64)
            const unsigned __int128 prod = static_cast<unsigned __int128>(state_.gpr[insn.ra]) *
                                           static_cast<unsigned __int128>(state_.gpr[insn.rb]);
            state_.gpr[insn.rd] = static_cast<uint64_t>(prod >> 64);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 73u: { // MULHD (signed 64x64 -> high 64)
            const __int128 prod = static_cast<__int128>(static_cast<int64_t>(state_.gpr[insn.ra])) *
                                  static_cast<__int128>(static_cast<int64_t>(state_.gpr[insn.rb]));
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<unsigned __int128>(prod) >> 64);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 136u: { // SUBFE (rd = ~ra + rb + CA)
            const uint64_t ca = (state_.xer & 0x20000000u) ? 1ULL : 0ULL;
            const unsigned __int128 sum = static_cast<unsigned __int128>(~state_.gpr[insn.ra]) +
                                          static_cast<unsigned __int128>(state_.gpr[insn.rb]) + ca;
            state_.gpr[insn.rd] = static_cast<uint64_t>(sum);
            if (sum >> 64) state_.xer |= 0x20000000u; else state_.xer &= ~0x20000000u;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 138u: { // ADDE (rd = ra + rb + CA)
            const uint64_t ca = (state_.xer & 0x20000000u) ? 1ULL : 0ULL;
            const unsigned __int128 sum = static_cast<unsigned __int128>(state_.gpr[insn.ra]) +
                                          static_cast<unsigned __int128>(state_.gpr[insn.rb]) + ca;
            state_.gpr[insn.rd] = static_cast<uint64_t>(sum);
            if (sum >> 64) state_.xer |= 0x20000000u; else state_.xer &= ~0x20000000u;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 122u: { // POPCNTB (per-byte popcount: RS=insn.rd, RA=insn.ra)
            const uint64_t s = state_.gpr[insn.rd];
            uint64_t res = 0;
            for (int b = 0; b < 8; ++b) {
                const uint8_t byte_val = static_cast<uint8_t>((s >> (b * 8)) & 0xFFu);
                res |= static_cast<uint64_t>(__builtin_popcount(byte_val)) << (b * 8);
            }
            state_.gpr[insn.ra] = res;
            return true;
        }
        case 508u: { // CMPB (compare bytes: RS=insn.rd, RA=insn.ra, RB=insn.rb)
            const uint64_t s = state_.gpr[insn.rd];
            const uint64_t b = state_.gpr[insn.rb];
            uint64_t res = 0;
            for (int i = 0; i < 8; ++i) {
                const uint8_t sb = static_cast<uint8_t>((s >> (i * 8)) & 0xFFu);
                const uint8_t bb = static_cast<uint8_t>((b >> (i * 8)) & 0xFFu);
                if (sb == bb) {
                    res |= 0xFFULL << (i * 8);
                }
            }
            state_.gpr[insn.ra] = res;
            return true;
        }
        case 11u: { // MULHWU
            const uint64_t a = static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint64_t b = static_cast<uint32_t>(state_.gpr[insn.rb]);
            state_.gpr[insn.rd] = (a * b) >> 32;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 75u: { // MULHW
            const int64_t a = static_cast<int32_t>(state_.gpr[insn.ra]);
            const int64_t b = static_cast<int32_t>(state_.gpr[insn.rb]);
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>((a * b) >> 32)));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 104u: { // NEG / NEGO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t r = 0ULL - a;
            state_.gpr[insn.rd] = r;
            if (oe) set_ov(a == static_cast<uint64_t>(INT64_MIN));
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 200u: { // SUBFZE / SUBFZEO
            const uint64_t na = ~state_.gpr[insn.ra];
            const uint64_t ca = (state_.xer & 0x20000000u) ? 1ULL : 0ULL;
            const unsigned __int128 sum = static_cast<unsigned __int128>(na) + ca;
            const uint64_t r = static_cast<uint64_t>(sum);
            state_.xer = (state_.xer & ~0x20000000u) | (sum > UINT64_MAX ? 0x20000000u : 0u);
            if (oe) set_ov(state_.gpr[insn.ra] == static_cast<uint64_t>(INT64_MIN) && ca == 0ULL);
            state_.gpr[insn.rd] = r;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 202u: { // ADDZE / ADDZEO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t ca = (state_.xer & 0x20000000u) ? 1ULL : 0ULL;
            const unsigned __int128 sum = static_cast<unsigned __int128>(a) + ca;
            const uint64_t r = static_cast<uint64_t>(sum);
            state_.xer = (state_.xer & ~0x20000000u) | (sum > UINT64_MAX ? 0x20000000u : 0u);
            if (oe) set_ov(a == static_cast<uint64_t>(INT64_MAX) && ca == 1ULL);
            state_.gpr[insn.rd] = r;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 232u: { // SUBFME / SUBFMEO
            const uint64_t na = ~state_.gpr[insn.ra];
            const uint64_t ca = (state_.xer & 0x20000000u) ? 1ULL : 0ULL;
            const unsigned __int128 sum = static_cast<unsigned __int128>(na) + UINT64_MAX + ca;
            const uint64_t r = static_cast<uint64_t>(sum);
            state_.xer = (state_.xer & ~0x20000000u) | (sum > UINT64_MAX ? 0x20000000u : 0u);
            if (oe) {
                const int64_t sa = static_cast<int64_t>(na);
                const int64_t sr = static_cast<int64_t>(r);
                set_ov((sa < 0) && (sr >= 0));
            }
            state_.gpr[insn.rd] = r;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 234u: { // ADDME / ADDMEO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t ca = (state_.xer & 0x20000000u) ? 1ULL : 0ULL;
            const unsigned __int128 sum = static_cast<unsigned __int128>(a) + UINT64_MAX + ca;
            const uint64_t r = static_cast<uint64_t>(sum);
            state_.xer = (state_.xer & ~0x20000000u) | (sum > UINT64_MAX ? 0x20000000u : 0u);
            if (oe) {
                const int64_t sa = static_cast<int64_t>(a);
                const int64_t sr = static_cast<int64_t>(r);
                set_ov((sa < 0) && (sr >= 0));
            }
            state_.gpr[insn.rd] = r;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 233u: { // MULLD / MULLDO
            const __int128 a = static_cast<int64_t>(state_.gpr[insn.ra]);
            const __int128 b = static_cast<int64_t>(state_.gpr[insn.rb]);
            const __int128 prod = a * b;
            const int64_t r = static_cast<int64_t>(prod);
            state_.gpr[insn.rd] = static_cast<uint64_t>(r);
            if (oe) set_ov(prod != static_cast<__int128>(r));
            if (insn.rc_bit) UpdateCr0Signed(r);
            return true;
        }
        case 266u: { // ADD / ADDO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const uint64_t r = a + b;
            state_.gpr[insn.rd] = r;
            if (oe) set_ov(static_cast<int64_t>((~(a ^ b)) & (a ^ r)) < 0);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 10u: { // ADDC / ADDCO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const uint64_t r = a + b;
            state_.gpr[insn.rd] = r;
            if (r < a) state_.xer |= 0x20000000u;
            else state_.xer &= ~0x20000000u;
            if (oe) set_ov(static_cast<int64_t>((~(a ^ b)) & (a ^ r)) < 0);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 40u: { // SUBF / SUBFO
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const uint64_t r = b - a;
            state_.gpr[insn.rd] = r;
            if (oe) set_ov(static_cast<int64_t>((b ^ r) & (~a ^ r)) < 0);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(r));
            return true;
        }
        case 235u: { // MULLW / MULLWO
            const int64_t a = static_cast<int32_t>(state_.gpr[insn.ra]);
            const int64_t b = static_cast<int32_t>(state_.gpr[insn.rb]);
            const int64_t prod = a * b;
            state_.gpr[insn.rd] = static_cast<uint64_t>(prod);
            if (oe) set_ov(prod < static_cast<int64_t>(INT32_MIN) || prod > static_cast<int64_t>(INT32_MAX));
            if (insn.rc_bit) UpdateCr0Signed(prod);
            return true;
        }
        case 457u:
        case 457u | 512u: { // DIVDU / DIVDUO
            const bool oe = (insn.xo & 512u) != 0;
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t b = state_.gpr[insn.rb];
            const bool overflow = (b == 0);
            if (!overflow) state_.gpr[insn.rd] = a / b;
            if (oe) {
                if (overflow) state_.xer |= 0xC0000000u; // OV | SO
                else state_.xer &= ~0x40000000u;
            }
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 459u:
        case 459u | 512u: { // DIVWU / DIVWUO
            const bool oe = (insn.xo & 512u) != 0;
            const uint32_t a = static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t b = static_cast<uint32_t>(state_.gpr[insn.rb]);
            const bool overflow = (b == 0);
            if (!overflow) state_.gpr[insn.rd] = a / b;
            if (oe) {
                if (overflow) state_.xer |= 0xC0000000u;
                else state_.xer &= ~0x40000000u;
            }
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 489u:
        case 489u | 512u: { // DIVD / DIVDO
            const bool oe = (insn.xo & 512u) != 0;
            const int64_t a = static_cast<int64_t>(state_.gpr[insn.ra]);
            const int64_t b = static_cast<int64_t>(state_.gpr[insn.rb]);
            const bool overflow = (b == 0) || (a == INT64_MIN && b == -1);
            if (!overflow) state_.gpr[insn.rd] = static_cast<uint64_t>(a / b);
            if (oe) {
                if (overflow) state_.xer |= 0xC0000000u;
                else state_.xer &= ~0x40000000u;
            }
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.rd]));
            return true;
        }
        case 491u:
        case 491u | 512u: { // DIVW / DIVWO
            const bool oe = (insn.xo & 512u) != 0;
            const int32_t a = static_cast<int32_t>(state_.gpr[insn.ra]);
            const int32_t b = static_cast<int32_t>(state_.gpr[insn.rb]);
            const bool overflow = (b == 0) || (a == INT32_MIN && b == -1);
            if (!overflow) {
                state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(a / b));
            }
            if (oe) {
                if (overflow) state_.xer |= 0xC0000000u;
                else state_.xer &= ~0x40000000u;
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
        case 22u: state_.fpr[insn.rd] = static_cast<float>(std::sqrt(state_.fpr[insn.rb])); return true; // FSQRTS
        case 24u: state_.fpr[insn.rd] = static_cast<float>(1.0 / state_.fpr[insn.rb]); return true; // FRES
        case 25u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] * state_.fpr[insn.rc]); return true; // FMULS
        case 28u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] * state_.fpr[insn.rc] - state_.fpr[insn.rb]); return true; // FMSUBS
        case 29u: state_.fpr[insn.rd] = static_cast<float>(state_.fpr[insn.ra] * state_.fpr[insn.rc] + state_.fpr[insn.rb]); return true; // FMADDS
        case 30u: state_.fpr[insn.rd] = static_cast<float>(-(state_.fpr[insn.ra] * state_.fpr[insn.rc] - state_.fpr[insn.rb])); return true; // FNMSUBS
        case 31u: state_.fpr[insn.rd] = static_cast<float>(-(state_.fpr[insn.ra] * state_.fpr[insn.rc] + state_.fpr[insn.rb])); return true; // FNMADDS
        default:
            state_.trap_reason = PpuTrapReason::UnimplementedOpcode;
            state_.trap_info = insn.raw;
            return false;
    }
}

bool PpuInterpreter::ExecOpcode63(const PpuDecodedInsn& insn) {
    const uint32_t xo5 = (insn.raw >> 1) & 0x1Fu;
    switch (insn.xo) {
        case 0u:  // FCMPU
        case 32u: { // FCMPO
            const int field = (insn.rd >> 2) & 7;
            UpdateCrFieldFloat(field, state_.fpr[insn.ra], state_.fpr[insn.rb]);
            return true;
        }
        case 8u: { // FCPSGN
            state_.fpr[insn.rd] = std::copysign(state_.fpr[insn.rb], state_.fpr[insn.ra]);
            return true;
        }
        case 12u: { // FRSP
            state_.fpr[insn.rd] = static_cast<double>(static_cast<float>(state_.fpr[insn.rb]));
            return true;
        }
        case 392u: { // FRIN (round to nearest, ties away from zero)
            state_.fpr[insn.rd] = std::round(state_.fpr[insn.rb]);
            return true;
        }
        case 424u: { // FRIZ (round toward zero)
            state_.fpr[insn.rd] = std::trunc(state_.fpr[insn.rb]);
            return true;
        }
        case 456u: { // FRIP (round toward +inf)
            state_.fpr[insn.rd] = std::ceil(state_.fpr[insn.rb]);
            return true;
        }
        case 488u: { // FRIM (round toward -inf)
            state_.fpr[insn.rd] = std::floor(state_.fpr[insn.rb]);
            return true;
        }
        case 14u: { // FCTIW (round to nearest even / current mode -> default nearbyint)
            const int32_t iv = static_cast<int32_t>(std::nearbyint(state_.fpr[insn.rb]));
            uint64_t bits = static_cast<uint32_t>(iv);
            std::memcpy(&state_.fpr[insn.rd], &bits, sizeof(bits));
            return true;
        }
        case 15u: { // FCTIWZ
            const int32_t iv = static_cast<int32_t>(std::trunc(state_.fpr[insn.rb]));
            uint64_t bits = static_cast<uint32_t>(iv);
            std::memcpy(&state_.fpr[insn.rd], &bits, sizeof(bits));
            return true;
        }
        case 40u: { // FNEG
            state_.fpr[insn.rd] = -state_.fpr[insn.rb];
            return true;
        }
        case 72u: { // FMR
            state_.fpr[insn.rd] = state_.fpr[insn.rb];
            return true;
        }
        case 136u: { // FNABS
            state_.fpr[insn.rd] = -std::fabs(state_.fpr[insn.rb]);
            return true;
        }
        case 264u: { // FABS
            state_.fpr[insn.rd] = std::fabs(state_.fpr[insn.rb]);
            return true;
        }
        case 38u: { // MTFSB1
            const uint32_t crb = (insn.raw >> 21) & 0x1Fu;
            const uint32_t bit = 31u - crb;
            state_.fpscr |= (1u << bit);
            if (bit <= 1u) {
                switch (state_.fpscr & 0x3u) {
                    case 0u: std::fesetround(FE_TONEAREST);  break;
                    case 1u: std::fesetround(FE_TOWARDZERO); break;
                    case 2u: std::fesetround(FE_UPWARD);     break;
                    case 3u: std::fesetround(FE_DOWNWARD);   break;
                }
            }
            return true;
        }
        case 64u: { // MCRFS
            const uint32_t crfd = (insn.raw >> 23) & 0x7u;
            const uint32_t crfs = (insn.raw >> 18) & 0x7u;
            const uint32_t src_shift = (7u - crfs) * 4u;
            const uint32_t dst_shift = (7u - crfd) * 4u;
            const uint32_t val = (state_.fpscr >> src_shift) & 0xFu;
            state_.cr = (state_.cr & ~(0xFu << dst_shift)) | (val << dst_shift);
            return true;
        }
        case 70u: { // MTFSB0
            const uint32_t crb = (insn.raw >> 21) & 0x1Fu;
            const uint32_t bit = 31u - crb;
            state_.fpscr &= ~(1u << bit);
            if (bit <= 1u) {
                switch (state_.fpscr & 0x3u) {
                    case 0u: std::fesetround(FE_TONEAREST);  break;
                    case 1u: std::fesetround(FE_TOWARDZERO); break;
                    case 2u: std::fesetround(FE_UPWARD);     break;
                    case 3u: std::fesetround(FE_DOWNWARD);   break;
                }
            }
            return true;
        }
        case 134u: { // MTFSFI
            const uint32_t crfd = (insn.raw >> 23) & 0x7u;
            const uint32_t imm = (insn.raw >> 12) & 0xFu;
            const uint32_t shift = (7u - crfd) * 4u;
            state_.fpscr = (state_.fpscr & ~(0xFu << shift)) | (imm << shift);
            if (crfd == 7u) {
                switch (state_.fpscr & 0x3u) {
                    case 0u: std::fesetround(FE_TONEAREST);  break;
                    case 1u: std::fesetround(FE_TOWARDZERO); break;
                    case 2u: std::fesetround(FE_UPWARD);     break;
                    case 3u: std::fesetround(FE_DOWNWARD);   break;
                }
            }
            return true;
        }
        case 583u: { // MFFS
            uint64_t bits = static_cast<uint64_t>(state_.fpscr);
            std::memcpy(&state_.fpr[insn.rd], &bits, sizeof(bits));
            return true;
        }
        case 711u: { // MTFSF
            const uint32_t fm = (insn.raw >> 17) & 0xFFu;
            uint64_t bits = 0;
            std::memcpy(&bits, &state_.fpr[insn.rb], sizeof(bits));
            uint32_t mask = 0;
            for (int i = 0; i < 8; ++i) {
                if (fm & (1u << i)) mask |= (0xFu << (i * 4));
            }
            state_.fpscr = (state_.fpscr & ~mask) | (static_cast<uint32_t>(bits) & mask);
            if (fm & 0x1u) {
                switch (state_.fpscr & 0x3u) {
                    case 0u: std::fesetround(FE_TONEAREST);  break;
                    case 1u: std::fesetround(FE_TOWARDZERO); break;
                    case 2u: std::fesetround(FE_UPWARD);     break;
                    case 3u: std::fesetround(FE_DOWNWARD);   break;
                }
            }
            return true;
        }
        case 814u: { // FCTID
            const int64_t iv = static_cast<int64_t>(std::nearbyint(state_.fpr[insn.rb]));
            std::memcpy(&state_.fpr[insn.rd], &iv, sizeof(iv));
            return true;
        }
        case 815u: { // FCTIDZ
            const int64_t iv = static_cast<int64_t>(std::trunc(state_.fpr[insn.rb]));
            std::memcpy(&state_.fpr[insn.rd], &iv, sizeof(iv));
            return true;
        }
        case 846u: { // FCFID
            int64_t iv = 0;
            std::memcpy(&iv, &state_.fpr[insn.rb], sizeof(iv));
            state_.fpr[insn.rd] = static_cast<double>(iv);
            return true;
        }
        default:
            break;
    }
    auto update_fprf = [&](double r) {
        uint32_t fprf = 0u;
        if (std::isnan(r)) {
            fprf = 0x11u; // QNaN
        } else if (std::isinf(r)) {
            fprf = (r < 0.0) ? 0x09u : 0x05u; // -Inf / +Inf
        } else if (r == 0.0) {
            fprf = std::signbit(r) ? 0x12u : 0x02u; // -0 / +0
        } else if (std::fabs(r) < 2.2250738585072014e-308) {
            fprf = (r < 0.0) ? 0x18u : 0x14u; // -denorm / +denorm
        } else {
            fprf = (r < 0.0) ? 0x08u : 0x04u; // -norm / +norm
        }
        state_.fpscr = (state_.fpscr & ~(0x1Fu << 12)) | (fprf << 12);
    };
    switch (xo5) {
        case 18u: { // FDIV
            const double a = state_.fpr[insn.ra];
            const double b = state_.fpr[insn.rb];
            if (b == 0.0) {
                if (a == 0.0) {
                    state_.fpscr |= 0x80000000u | 0x20000000u | 0x00100000u; // FX | VX | VXZDZ
                } else if (!std::isnan(a)) {
                    state_.fpscr |= 0x80000000u | 0x04000000u; // FX | ZX
                }
            } else if (std::isinf(a) && std::isinf(b)) {
                state_.fpscr |= 0x80000000u | 0x20000000u | 0x00080000u; // FX | VX | VXIDI
            }
            const double res = a / b;
            state_.fpr[insn.rd] = res;
            update_fprf(res);
            return true;
        }
        case 20u: state_.fpr[insn.rd] = state_.fpr[insn.ra] - state_.fpr[insn.rb]; return true; // FSUB
        case 21u: state_.fpr[insn.rd] = state_.fpr[insn.ra] + state_.fpr[insn.rb]; return true; // FADD
        case 22u: { // FSQRT
            const double b = state_.fpr[insn.rb];
            if (b < 0.0) {
                state_.fpscr |= 0x80000000u | 0x20000000u | 0x00000200u; // FX | VX | VXSQRT
            }
            const double res = std::sqrt(b);
            state_.fpr[insn.rd] = res;
            update_fprf(res);
            return true;
        }
        case 23u: state_.fpr[insn.rd] = (state_.fpr[insn.ra] >= 0.0) ? state_.fpr[insn.rc] : state_.fpr[insn.rb]; return true; // FSEL
        case 24u: state_.fpr[insn.rd] = 1.0 / state_.fpr[insn.rb]; return true; // FRE
        case 25u: state_.fpr[insn.rd] = state_.fpr[insn.ra] * state_.fpr[insn.rc]; return true; // FMUL
        case 26u: state_.fpr[insn.rd] = 1.0 / std::sqrt(state_.fpr[insn.rb]); return true; // FRSQRTE
        case 28u: state_.fpr[insn.rd] = std::fma(state_.fpr[insn.ra], state_.fpr[insn.rc], -state_.fpr[insn.rb]); return true; // FMSUB
        case 29u: state_.fpr[insn.rd] = std::fma(state_.fpr[insn.ra], state_.fpr[insn.rc], state_.fpr[insn.rb]); return true; // FMADD
        case 30u: state_.fpr[insn.rd] = -std::fma(state_.fpr[insn.ra], state_.fpr[insn.rc], -state_.fpr[insn.rb]); return true; // FNMSUB
        case 31u: state_.fpr[insn.rd] = -std::fma(state_.fpr[insn.ra], state_.fpr[insn.rc], state_.fpr[insn.rb]); return true; // FNMADD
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
        case 2u: { // TDI
            const uint32_t to = insn.rd;
            const int64_t sa = static_cast<int64_t>(state_.gpr[insn.ra]);
            const int64_t sb = static_cast<int64_t>(insn.simm);
            const uint64_t ua = static_cast<uint64_t>(sa);
            const uint64_t ub = static_cast<uint64_t>(sb);
            const bool cond = ((to & 0x10u) && sa < sb) ||
                              ((to & 0x08u) && sa > sb) ||
                              ((to & 0x04u) && ua == ub) ||
                              ((to & 0x02u) && ua < ub) ||
                              ((to & 0x01u) && ua > ub);
            if (cond) {
                state_.trap_reason = PpuTrapReason::TrapInstruction;
                state_.trap_info = raw;
                ok = false;
            }
            break;
        }
        case 3u: { // TWI
            const uint32_t to = insn.rd;
            const int32_t sa = static_cast<int32_t>(state_.gpr[insn.ra]);
            const int32_t sb = static_cast<int32_t>(insn.simm);
            const uint32_t ua = static_cast<uint32_t>(sa);
            const uint32_t ub = static_cast<uint32_t>(sb);
            const bool cond = ((to & 0x10u) && sa < sb) ||
                              ((to & 0x08u) && sa > sb) ||
                              ((to & 0x04u) && ua == ub) ||
                              ((to & 0x02u) && ua < ub) ||
                              ((to & 0x01u) && ua > ub);
            if (cond) {
                state_.trap_reason = PpuTrapReason::TrapInstruction;
                state_.trap_info = raw;
                ok = false;
            }
            break;
        }
        case 4u:
            ok = ExecOpcode4(insn);
            break;
        case 7u: { // MULLI
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(state_.gpr[insn.ra]) * static_cast<int64_t>(insn.simm));
            break;
        }
        case 8u: { // SUBFIC
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t imm = static_cast<uint64_t>(static_cast<int64_t>(insn.simm));
            state_.gpr[insn.rd] = imm - a;
            if (imm >= a) state_.xer |= 0x20000000u; else state_.xer &= ~0x20000000u;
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
        case 12u: { // ADDIC
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t r = a + static_cast<uint64_t>(static_cast<int64_t>(insn.simm));
            state_.gpr[insn.rd] = r;
            if (r < a) state_.xer |= 0x20000000u; else state_.xer &= ~0x20000000u;
            break;
        }
        case 13u: { // ADDIC.
            const uint64_t a = state_.gpr[insn.ra];
            const uint64_t r = a + static_cast<uint64_t>(static_cast<int64_t>(insn.simm));
            state_.gpr[insn.rd] = r;
            if (r < a) state_.xer |= 0x20000000u; else state_.xer &= ~0x20000000u;
            UpdateCr0Signed(static_cast<int64_t>(r));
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
        case 20u: { // RLWIMI
            const uint32_t r = rotl32(static_cast<uint32_t>(state_.gpr[insn.rd]), insn.rb);
            const uint32_t m = build_mask32(insn.rc, insn.me);
            state_.gpr[insn.ra] = (r & m) | (static_cast<uint32_t>(state_.gpr[insn.ra]) & ~m);
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            break;
        }
        case 21u: { // RLWINM
            const uint32_t r = rotl32(static_cast<uint32_t>(state_.gpr[insn.rd]), insn.rb);
            const uint32_t m = build_mask32(insn.rc, insn.me);
            state_.gpr[insn.ra] = r & m;
            if (insn.rc_bit) UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            break;
        }
        case 23u: { // RLWNM
            const uint32_t r = rotl32(static_cast<uint32_t>(state_.gpr[insn.rd]), static_cast<uint32_t>(state_.gpr[insn.rb] & 31u));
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
        case 27u: // XORIS
            state_.gpr[insn.ra] = state_.gpr[insn.rd] ^ (static_cast<uint64_t>(insn.uimm) << 16);
            break;
        case 28u: // ANDI.
            state_.gpr[insn.ra] = state_.gpr[insn.rd] & insn.uimm;
            UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            break;
        case 29u: // ANDIS.
            state_.gpr[insn.ra] = state_.gpr[insn.rd] & (static_cast<uint64_t>(insn.uimm) << 16);
            UpdateCr0Signed(static_cast<int64_t>(state_.gpr[insn.ra]));
            break;
        case 30u:
            ok = ExecOpcode30(insn);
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
        case 33u: { // LWZU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            uint32_t v = 0;
            if (!ReadBe32(addr, v)) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = v;
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 34u: { // LBZ
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = memory_[addr];
            break;
        }
        case 35u: { // LBZU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = memory_[addr];
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 36u: { // STW
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (!WriteBe32(addr, static_cast<uint32_t>(state_.gpr[insn.rd]))) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; }
            break;
        }
        case 37u: { // STWU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (!WriteBe32(addr, static_cast<uint32_t>(state_.gpr[insn.rd]))) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 38u: { // STB
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            memory_[addr] = static_cast<uint8_t>(state_.gpr[insn.rd] & 0xFFu);
            break;
        }
        case 39u: { // STBU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (addr >= MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            memory_[addr] = static_cast<uint8_t>(state_.gpr[insn.rd] & 0xFFu);
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 42u: { // LHA
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(read_be16(MemPtr() + addr))));
            break;
        }
        case 40u: { // LHZ
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.gpr[insn.rd] = read_be16(MemPtr() + addr);
            break;
        }
        case 44u: { // STH
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 2 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be16(MemPtr() + addr, static_cast<uint16_t>(state_.gpr[insn.rd] & 0xFFFFu));
            break;
        }
        case 46u: { // LMW rt, d(ra)
            uint32_t ea = static_cast<uint32_t>((insn.ra == 0 ? 0ULL : state_.gpr[insn.ra]) + static_cast<int64_t>(insn.simm));
            for (uint32_t r = insn.rd; r < 32u; ++r, ea += 4u) {
                uint32_t val = 0;
                if (!ReadBe32(ea, val)) return false;
                if (!(r == insn.ra && insn.ra != 0)) {
                    state_.gpr[r] = val;
                }
            }
            break;
        }
        case 47u: { // STMW rs, d(ra)
            uint32_t ea = static_cast<uint32_t>((insn.ra == 0 ? 0ULL : state_.gpr[insn.ra]) + static_cast<int64_t>(insn.simm));
            for (uint32_t r = insn.rd; r < 32u; ++r, ea += 4u) {
                if (!WriteBe32(ea, static_cast<uint32_t>(state_.gpr[r]))) return false;
            }
            break;
        }
        case 48u: { // LFS
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.fpr[insn.rd] = static_cast<double>(read_be_f32(MemPtr() + addr));
            break;
        }
        case 49u: { // LFSU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.fpr[insn.rd] = static_cast<double>(read_be_f32(MemPtr() + addr));
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 50u: { // LFD
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.fpr[insn.rd] = read_be_f64(MemPtr() + addr);
            break;
        }
        case 51u: { // LFDU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            state_.fpr[insn.rd] = read_be_f64(MemPtr() + addr);
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 52u: { // STFS
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be_f32(MemPtr() + addr, static_cast<float>(state_.fpr[insn.rd]));
            break;
        }
        case 53u: { // STFSU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (addr + 4 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be_f32(MemPtr() + addr, static_cast<float>(state_.fpr[insn.rd]));
            state_.gpr[insn.ra] = addr;
            break;
        }
        case 54u: { // STFD
            const uint32_t base = (insn.ra == 0) ? 0u : static_cast<uint32_t>(state_.gpr[insn.ra]);
            const uint32_t addr = base + static_cast<uint32_t>(insn.simm);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be_f64(MemPtr() + addr, state_.fpr[insn.rd]);
            break;
        }
        case 55u: { // STFDU
            const uint32_t addr = static_cast<uint32_t>(state_.gpr[insn.ra]) + static_cast<uint32_t>(insn.simm);
            if (addr + 8 > MemLen()) { state_.trap_reason = PpuTrapReason::MemoryFault; state_.trap_info = addr; ok = false; break; }
            write_be_f64(MemPtr() + addr, state_.fpr[insn.rd]);
            state_.gpr[insn.ra] = addr;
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

uint32_t PpuInterpreter::BasicBlockHitCount(uint32_t pc) const {
    if (bb_hits_.empty()) return 0u;
    return bb_hits_[(pc >> 2) & (kBasicBlockTableSize - 1u)];
}

uint64_t PpuInterpreter::Run(uint64_t max_instructions) {
    uint64_t count = 0;
    uint32_t prev_pc = 0xFFFFFFFFu;
    while (count < max_instructions) {
        const uint32_t cur_pc = state_.cia;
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

uint64_t PpuInterpreter::RunBasicBlock(uint64_t max_instructions) {
    uint64_t count = 0;
    if (max_instructions == 0u) return 0u;
    if (!bb_hits_.empty()) {
        uint32_t& hits = bb_hits_[(state_.cia >> 2) & (kBasicBlockTableSize - 1u)];
        hits++;
        if (hits == kHotBlockThreshold) {
            state_.hot_blocks_detected++;
        }
    }
    while (count < max_instructions) {
        const uint32_t cur_pc = state_.cia;
        const uint8_t* mem = MemoryData();
        const uint32_t mem_sz = MemorySize();
        const bool is_sc = (mem && cur_pc + 4u <= mem_sz && (mem[cur_pc] >> 2) == 17u);
        if (!Step()) break;
        count++;
        if (is_sc || state_.cia != cur_pc + 4u) break;
    }
    return count;
}

void PpuInterpreter::SaveContext(PpuState& out) const {
    out = state_;
}

void PpuInterpreter::RestoreContext(const PpuState& in) {
    state_ = in;
    // Cell BE clears any active LL/SC reservation across a context switch.
    state_.reservation_valid = false;
    state_.reservation_addr = 0;
}

void PpuInterpreter::SwitchContext(PpuState& save_out, const PpuState& load_in) {
    save_out = state_;
    state_ = load_in;
    state_.reservation_valid = false;
    state_.reservation_addr = 0;
    context_switches_++;
}

void PpuInterpreter::InvalidateReservationLine(uint32_t addr) {
    ResEpochSlot(addr).fetch_add(1ULL, std::memory_order_acq_rel);
}

} // namespace rpcs3_wasm
