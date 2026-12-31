#include "audio/audio_bridge.h"
#include "cpu/ppu_interpreter.h"
#include "cpu/ppu_jit_ir.h"
#include "cpu/spu_interpreter.h"
#include "graphics/rsx_webgpu/rsx_webgpu.h"
#include "input/input_bridge.h"
#include "loader/elf_loader.h"
#include "loader/hle_subsystems.h"
#include "loader/iso9660_loader.h"
#include "loader/prx_loader.h"
#include "lv2/lv2_bridge.h"
#include "lv2/lv2_scheduler.h"
#include "platform/memory_budget.h"
#include "platform/platform_runtime.h"
#include "platform/ps3_memory_map.h"

#include <atomic>
#include <chrono>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace rpcs3_wasm;
using namespace rpcs3_wasm::rsx;

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (cond) {                                                            \
            g_passed++;                                                        \
        } else {                                                               \
            std::printf("[FAIL] %s (line %d): %s\n", __func__, __LINE__, msg); \
            g_failed++;                                                        \
        }                                                                      \
    } while (0)

static bool approx_eq(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

static uint32_t encode_d_form(uint32_t op, uint32_t rt, uint32_t ra, int16_t imm) {
    return (op << 26) | (rt << 21) | (ra << 16) | static_cast<uint16_t>(imm);
}

static uint32_t encode_x_form(uint32_t op, uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo, uint32_t rc = 0) {
    return (op << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1) | rc;
}

static uint32_t encode_spu_ri16(uint32_t op9, uint32_t rt, uint16_t imm16) {
    return (op9 << 23) | (static_cast<uint32_t>(imm16) << 7) | (rt & 0x7Fu);
}

static uint32_t encode_spu_rr(uint32_t op11, uint32_t rt, uint32_t ra, uint32_t rb) {
    return (op11 << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
}

void test_endianness() {
    uint8_t buf[8] = {};
    write_be16(buf, 0x1234u);
    CHECK(buf[0] == 0x12 && buf[1] == 0x34, "be16 byte order");
    CHECK(read_be16(buf) == 0x1234u, "be16 roundtrip");

    write_be32(buf, 0xDEADBEEFu);
    CHECK(buf[0] == 0xDE && buf[3] == 0xEF, "be32 byte order");
    CHECK(read_be32(buf) == 0xDEADBEEFu, "be32 roundtrip");

    write_be64(buf, 0x0102030405060708ULL);
    CHECK(read_be64(buf) == 0x0102030405060708ULL, "be64 roundtrip");

    write_be_f32(buf, 3.25f);
    CHECK(approx_eq(read_be_f32(buf), 3.25f), "be_f32 roundtrip");

    write_be_f64(buf, -123.456789);
    CHECK(approx_eq(read_be_f64(buf), -123.456789, 1e-8), "be_f64 roundtrip");
}

void test_memory_budget() {
    auto& mb = MemoryBudget::Instance();
    mb.Reset();
    CHECK(kMemoryLimitBytes == 2'300'000'000ULL, "limit must be 2,300,000,000 bytes");
    CHECK(kMemoryWarningThreshold == 1'840'000'000ULL, "80% warning threshold");
    CHECK(kMemoryEvictThreshold == 2'070'000'000ULL, "90% evict threshold");

    bool evicted = false;
    mb.RegisterEvictionCallback("test_cache", [&](uint64_t needed) -> uint64_t {
        evicted = true;
        uint64_t can_free = 300'000'000ULL;
        uint64_t f = needed < can_free ? needed : can_free;
        mb.Release(MemoryCategory::EmulatorCache, f);
        return f;
    });

    CHECK(mb.TryReserve(MemoryCategory::WasmLinear, 1'500'000'000ULL), "reserve below 80%");
    CHECK(mb.GetStatus() == MemoryStatus::Normal, "status normal below 80%");

    CHECK(mb.TryReserve(MemoryCategory::EmulatorCache, 350'000'000ULL), "reserve to >80%");
    CHECK(mb.GetStatus() == MemoryStatus::Warning80, "status Warning80 at 80.4%");

    // Push past 90% to trigger eviction callback
    CHECK(mb.TryReserve(MemoryCategory::GpuResource, 300'000'000ULL), "reserve past 90% succeeds after eviction");
    CHECK(evicted, "eviction callback was triggered at 90%");
    CHECK(mb.TotalTrackedBytes() <= kMemoryLimitBytes, "total stays <= 2.3GB");

    // Exceeding hard limit must fail safely and raise stop_requested
    CHECK(!mb.TryReserve(MemoryCategory::WasmLinear, 1'000'000'000ULL), "reject over 2.3GB cap");
    CHECK(mb.ShouldStopSafely(), "safe stop requested on hard limit breach");

    mb.Reset();
    mb.ClearEvictionCallbacks();
}

void test_ppu_interpreter() {
    MemoryBudget::Instance().Reset();
    PpuInterpreter ppu(64 * 1024);

    // Program at 0x100:
    // addi r3, r0, 10
    // addi r4, r0, 32
    // add  r5, r3, r4        -> r5 = 42
    // mullw r6, r3, r4       -> r6 = 320
    // stw  r5, 0x200(r0)     -> mem[0x200] = 42
    // lwz  r7, 0x200(r0)     -> r7 = 42
    // addi r11, r0, 3        -> sys_process_exit
    // sc
    const uint32_t prog[] = {
        encode_d_form(14, 3, 0, 10),
        encode_d_form(14, 4, 0, 32),
        encode_x_form(31, 5, 3, 4, 266),
        encode_x_form(31, 6, 3, 4, 235),
        encode_d_form(36, 5, 0, 0x200),
        encode_d_form(32, 7, 0, 0x200),
        encode_d_form(14, 11, 0, 3),
        0x44000002u // sc
    };

    for (size_t i = 0; i < sizeof(prog) / sizeof(prog[0]); ++i) {
        CHECK(ppu.WriteBe32(0x100 + static_cast<uint32_t>(i * 4), prog[i]), "write insn");
    }

    // Floating-point & VMX state test
    ppu.State().vr[1].f32[0] = 1.0f; ppu.State().vr[1].f32[1] = 2.0f;
    ppu.State().vr[1].f32[2] = 3.0f; ppu.State().vr[1].f32[3] = 4.0f;
    ppu.State().vr[2].f32[0] = 5.0f; ppu.State().vr[2].f32[1] = 6.0f;
    ppu.State().vr[2].f32[2] = 7.0f; ppu.State().vr[2].f32[3] = 8.0f;
    // vaddfp v3, v1, v2 (op=4, xo=10)
    CHECK(ppu.WriteBe32(0x120, (4u << 26) | (3u << 21) | (1u << 16) | (2u << 11) | 10u), "write vaddfp");

    Lv2Bridge lv2;
    ppu.SetSyscallHandler([&](PpuState& s, uint64_t num) -> int64_t {
        return lv2.HandleSyscall(s, ppu.MemoryData(), ppu.MemorySize(), num);
    });

    ppu.State().cia = 0x100;
    ppu.Run(32);

    CHECK(ppu.State().gpr[5] == 42, "PPU ADD result == 42");
    CHECK(ppu.State().gpr[6] == 320, "PPU MULLW result == 320");
    CHECK(ppu.State().gpr[7] == 42, "PPU STW/LWZ big-endian roundtrip == 42");
    CHECK(lv2.ProcessExited(), "LV2 sys_process_exit halted PPU");
    CHECK(lv2.ExitCode() == 10, "LV2 exit code == r3 == 10");

    // Step single VMX instruction at 0x120
    ppu.State().trap_reason = PpuTrapReason::None;
    ppu.State().cia = 0x120;
    CHECK(ppu.Step(), "Step VMX VADDFP");
    CHECK(approx_eq(ppu.State().vr[3].f32[0], 6.0f) && approx_eq(ppu.State().vr[3].f32[3], 12.0f),
          "VMX VADDFP lane results");

    // Re-run at 0x120 to verify decode cache hit
    ppu.State().cia = 0x120;
    const uint64_t prev_hits = ppu.State().decode_cache_hits;
    CHECK(ppu.Step(), "Step VMX VADDFP cached");
    CHECK(ppu.State().decode_cache_hits == prev_hits + 1, "Decode cache hit incremented");
}

void test_spu_interpreter() {
    MemoryBudget::Instance().Reset();
    std::vector<uint8_t> main_mem(4096, 0);
    SpuInterpreter spu;
    spu.AttachMainMemory(main_mem.data(), static_cast<uint32_t>(main_mem.size()));

    // Write test pattern to main memory and DMA GET into Local Store
    write_be32(main_mem.data() + 0x100, 0xCAFEBABEu);
    MfcCommand get_cmd{0x200, 0x100, 0, 16, 1, MFC_GET_CMD};
    CHECK(spu.ExecuteMfcDma(get_cmd), "MFC GET DMA succeeds");
    uint32_t got = 0;
    CHECK(spu.ReadLsBe32(0x200, got) && got == 0xCAFEBABEu, "MFC GET copied payload accurately");

    // SPU program at LS 0x0:
    // IL r3, 20
    // IL r4, 22
    // A  r5, r3, r4 -> 42
    // STOP 0x123
    CHECK(spu.WriteLsBe32(0x00, encode_spu_ri16(0x81u, 3, 20)), "write IL r3");
    CHECK(spu.WriteLsBe32(0x04, encode_spu_ri16(0x81u, 4, 22)), "write IL r4");
    CHECK(spu.WriteLsBe32(0x08, encode_spu_rr(0x0C0u, 5, 3, 4)), "write A r5,r3,r4");
    CHECK(spu.WriteLsBe32(0x0C, 0x00000123u), "write STOP 0x123");

    spu.State().pc = 0;
    spu.Run(16);

    CHECK(spu.State().gpr[5].u32[0] == 42, "SPU A result == 42");
    CHECK(spu.State().stop_reason == SpuStopReason::StopSignal, "SPU stopped cleanly");
    CHECK(spu.State().stop_code == 0x123u, "SPU stop code preserved");

    // DMA PUT back to main memory
    CHECK(spu.WriteLsBe32(0x300, 0x13579BDFu), "write LS pattern");
    MfcCommand put_cmd{0x300, 0x200, 0, 16, 2, MFC_PUT_CMD};
    CHECK(spu.ExecuteMfcDma(put_cmd), "MFC PUT DMA succeeds");
    CHECK(read_be32(main_mem.data() + 0x200) == 0x13579BDFu, "MFC PUT updated main memory");
}

void test_rsx_webgpu_backend() {
    MemoryBudget::Instance().Reset();
    RsxWebGpuBackend rsx;
    RsxCapabilityReport caps;
    caps.webgpu_available = true;
    caps.supports_bc_textures = false;
    caps.supports_timestamp_query = false;
    rsx.Initialize(caps);

    CHECK(rsx.Capabilities().warnings.size() >= 2, "explicit warnings for missing BC & timestamp-query");

    // Command stream: viewport, clear, draw_arrays, semaphore
    auto& cmd = rsx.Commands();
    cmd.ProcessMethod(NV4097_SET_VIEWPORT_HORIZONTAL, (1280u << 16) | 0u);
    cmd.ProcessMethod(NV4097_SET_VIEWPORT_VERTICAL, (720u << 16) | 0u);
    cmd.ProcessMethod(NV4097_SET_COLOR_CLEAR_VALUE, 0xFF112233u);
    cmd.ProcessMethod(NV4097_CLEAR_SURFACE, 0xF3u);
    cmd.ProcessMethod(NV4097_SET_BEGIN_END, static_cast<uint32_t>(RsxPrimitive::Triangles));
    cmd.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u); // count = 3
    cmd.ProcessMethod(NV4097_SET_SEMAPHORE_OFFSET, 0x40u);
    cmd.ProcessMethod(NV4097_BACK_END_WRITE_SEMAPHORE_RELEASE, 0x99u);

    CHECK(rsx.RecordedDraws().size() == 1, "draw call recorded");
    CHECK(rsx.RecordedDraws()[0].count == 3, "draw vertex count decoded");
    CHECK(rsx.Sync().ReadSemaphore(0x40u) == 0x99u, "semaphore updated");
    CHECK(rsx.Pipelines().Size() == 1, "pipeline cached on draw");

    // Shader translation test (FP with TEX + SAT + unsupported opcode detection)
    RsxShaderInsn tex_insn;
    tex_insn.op = RsxShaderOp::TEX;
    tex_insn.dst_index = 0;
    tex_insn.dst_is_output = true;
    tex_insn.tex_unit = 0;
    tex_insn.saturate = true;
    tex_insn.num_src = 1;
    tex_insn.src[0].type = RsxSrcRegType::Input;
    tex_insn.src[0].index = 2;
    tex_insn.is_end = true;

    auto res = rsx.Shaders().TranslateIR(RsxShaderStage::Fragment, {tex_insn}, 0xABCD1234u);
    CHECK(res.success, "WGSL fragment translation succeeded");
    CHECK(res.wgsl.find("textureSample(tex0, samp0") != std::string::npos, "WGSL contains textureSample");
    CHECK(res.wgsl.find("clamp(") != std::string::npos, "WGSL contains saturate clamp");

    auto res_cached = rsx.Shaders().TranslateIR(RsxShaderStage::Fragment, {tex_insn}, 0xABCD1234u);
    CHECK(res_cached.from_cache, "WGSL translation cache hit");

    RsxShaderInsn bad_insn;
    bad_insn.op = RsxShaderOp::UNSUPPORTED;
    bad_insn.raw_opcode = 0x3F;
    auto err_res = rsx.Shaders().TranslateIR(RsxShaderStage::Fragment, {bad_insn}, 0xDEAD0001u);
    CHECK(!err_res.success && !err_res.errors.empty(), "unsupported shader opcode fails explicitly");

    // Texture manager lazy upload + BC fallback
    CHECK(rsx.Textures().RegisterTexture(0x1000, 256, 256, 1, RsxTextureFormat::COMPRESSED_DXT1, 1), "register DXT1");
    CHECK(!rsx.Textures().Find(0x1000)->uploaded, "texture not uploaded lazily before bind");
    CHECK(rsx.Textures().EnsureUploaded(0x1000, 1, false), "ensure upload with BC disabled");
    CHECK(rsx.Textures().Find(0x1000)->needs_cpu_decode, "DXT1 flagged for CPU decode without BC");

    // Buffer manager WebGPU uniform alignment (256B)
    CHECK(RsxBufferManager::AlignSize(RsxBufferUsage::Uniform, 64) == 256, "uniform buffer aligned to 256B");
    uint64_t b1 = rsx.Buffers().AcquireBuffer(RsxBufferUsage::Uniform, 64, 1);
    rsx.Buffers().ReleaseBuffer(b1);
    uint64_t b2 = rsx.Buffers().AcquireBuffer(RsxBufferUsage::Uniform, 128, 2);
    CHECK(b1 == b2, "buffer pool reused released uniform buffer");

    // Render target MSAA clamping
    auto rt = rsx.RenderTargets().Resolve(RsxSurfaceColorFormat::A8R8G8B8, RsxSurfaceDepthFormat::Z24S8, 1280, 720, 0, 0, 8);
    CHECK(rt.sample_count == 1 && !rt.diagnostic.empty(), "MSAA 8x clamped to 1x with diagnostic");

    uint64_t fence = rsx.EndFrame();
    CHECK(fence == 1 && rsx.Sync().LastCompletedFence() == 1, "frame fence signaled and completed");
}

void test_audio_input_lv2() {
    // Audio ring buffer & resampling
    AudioBridge audio(1024);
    audio.SetOutputSampleRate(48000);
    std::vector<float> in(128 * 2, 0.5f);
    std::vector<float> out(128 * 2, 0.0f);
    CHECK(audio.PushFrames(in.data(), 128) == 128, "audio push 128 frames");
    CHECK(audio.PullFrames(out.data(), 128) == 128, "audio pull 128 frames");
    CHECK(approx_eq(out[0], 0.5f), "audio sample preserved");
    audio.PullFrames(out.data(), 4);
    CHECK(audio.Underruns() == 4, "audio underrun counter incremented");

    // Input bridge
    InputBridge input;
    PadState pad;
    pad.connected = true;
    pad.rumble_supported = true;
    pad.buttons = 0x4000u; // Cross
    input.UpdatePad(0, pad);
    CHECK(input.GetPad(0).connected && input.GetPad(0).buttons == 0x4000u, "pad 0 state updated");

    // LV2 unimplemented syscall tracking
    Lv2Bridge lv2;
    PpuState s;
    std::string tty;
    lv2.SetTtyCallback([&](const std::string& m) { tty += m; });
    uint8_t mem[64] = {};
    std::memcpy(mem, "Hello PS3", 9);
    s.gpr[4] = 0; s.gpr[5] = 9;
    CHECK(lv2.HandleSyscall(s, mem, sizeof(mem), 403) == 0 && tty == "Hello PS3", "LV2 sys_tty_write");
    CHECK(lv2.HandleSyscall(s, mem, sizeof(mem), 999) == static_cast<int64_t>(0x80010003LL), "LV2 unknown syscall returns ENOSYS");
    CHECK(lv2.UnimplementedSyscalls().size() == 1, "LV2 records unimplemented syscall");
}

void test_phase2_ppu_spu_elf_lv2() {
    // 1. MemoryBudget 95% throttle threshold
    auto& mb = MemoryBudget::Instance();
    mb.Reset();
    CHECK(kMemoryThrottleThreshold == 2'185'000'000ULL, "95% throttle threshold == 2,185,000,000 B");
    mb.SetObservedBytes(MemoryCategory::WasmLinear, 2'100'000'000ULL);
    CHECK(!mb.TryReserve(MemoryCategory::EmulatorCache, 100'000'000ULL), "throttle rejects cache alloc past 95%");
    CHECK(mb.GetStatus() == MemoryStatus::Throttle95, "status is Throttle95 at >95%");
    mb.Reset();

    // 2. PPU atomic LL/SC (LWARX/STWCX.), CNTLZW, EXTSB, LWBRX, RLDICL, VMX VMAXFP
    PpuInterpreter ppu(2 * 1024 * 1024);
    ppu.WriteBe32(0x400, 0x11223344u);
    ppu.State().gpr[1] = 0x400;
    ppu.State().gpr[2] = 0;
    ppu.State().gpr[8] = 0x55667788u;
    ppu.WriteBe32(0x100, encode_x_form(31, 3, 1, 2, 20));  // lwarx r3, r1, r2
    ppu.WriteBe32(0x104, encode_x_form(31, 8, 1, 2, 150)); // stwcx. r8, r1, r2
    ppu.WriteBe32(0x108, encode_x_form(31, 3, 4, 0, 26));  // cntlzw r4, r3
    ppu.WriteBe32(0x10C, encode_x_form(31, 5, 1, 2, 534)); // lwbrx r5, r1, r2
    ppu.State().cia = 0x100;
    ppu.Run(4);
    CHECK(ppu.State().gpr[3] == 0x11223344u, "LWARX loaded word");
    CHECK((ppu.State().cr >> 28) & 0x2u, "STWCX. set CR0.EQ on success");
    uint32_t stored = 0;
    ppu.ReadBe32(0x400, stored);
    CHECK(stored == 0x55667788u, "STWCX. stored word");
    CHECK(ppu.State().gpr[4] == 3, "CNTLZW(0x11223344) == 3");
    CHECK(ppu.State().gpr[5] == 0x88776655u, "LWBRX byte-reversed word");

    // 3. SPU SELB, SHUFB, CEQ, MPY, RCHCNT
    SpuInterpreter spu;
    spu.State().gpr[1].u32[0] = 0xAAAAAAAAu;
    spu.State().gpr[2].u32[0] = 0x55555555u;
    spu.State().gpr[3].u32[0] = 0xFFFF0000u;
    // SELB r4, r1, r2, r3 (op4=8, rt_rrr=4, rb=2, ra=1, rc_rrr=3)
    const uint32_t selb = (8u << 28) | (4u << 21) | (2u << 14) | (1u << 7) | 3u;
    spu.WriteLsBe32(0x00, selb);
    spu.State().pc = 0;
    CHECK(spu.Step(), "SPU SELB stepped");
    CHECK(spu.State().gpr[4].u32[0] == 0x5555AAAAu, "SPU SELB bit select result");

    // MPY r5, r6, r7
    spu.State().gpr[6].s32[0] = -12;
    spu.State().gpr[7].s32[0] = 10;
    spu.WriteLsBe32(0x04, encode_spu_rr(0x3C4u, 5, 6, 7));
    CHECK(spu.Step(), "SPU MPY stepped");
    CHECK(spu.State().gpr[5].s32[0] == -120, "SPU MPY(-12, 10) == -120");

    // 4. ELF64 loader: valid big-endian PPC64 ELF + OPD resolution + encrypted SELF rejection
    std::vector<uint8_t> self_buf = {'S', 'C', 'E', 0x00, 0x00, 0x00};
    self_buf.resize(128, 0);
    auto self_res = Elf64Loader::LoadIntoPpu(ppu, self_buf.data(), self_buf.size());
    CHECK(!self_res.success && self_res.is_encrypted_self, "SELF magic explicitly rejected");

    std::vector<uint8_t> elf(0x200, 0);
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2; // ELFCLASS64
    elf[5] = 2; // ELFDATA2MSB
    write_be16(elf.data() + 18, 21);     // EM_PPC64
    write_be64(elf.data() + 24, 0x100);  // e_entry (OPD addr)
    write_be64(elf.data() + 32, 64);     // e_phoff
    write_be16(elf.data() + 54, 56);     // e_phentsize
    write_be16(elf.data() + 56, 1);      // e_phnum
    // PT_LOAD segment: offset 0x100 -> vaddr 0x100, filesz 0x40, memsz 0x40
    write_be32(elf.data() + 64, 1);
    write_be64(elf.data() + 64 + 8, 0x100);
    write_be64(elf.data() + 64 + 16, 0x100);
    write_be64(elf.data() + 64 + 32, 0x40);
    write_be64(elf.data() + 64 + 40, 0x40);
    // OPD at 0x100: code=0x120, toc=0x130
    write_be64(elf.data() + 0x100, 0x120);
    write_be64(elf.data() + 0x108, 0x130);
    auto elf_res = Elf64Loader::LoadIntoPpu(ppu, elf.data(), elf.size());
    CHECK(elf_res.success, "valid ELF64 PPC64 loaded");
    CHECK(elf_res.resolved_entry_pc == 0x120 && elf_res.resolved_toc_r2 == 0x130, "ELF64 OPD resolved entry & TOC");

    // 5. LV2 mutex, semaphore, memory allocation, timebase frequency
    Lv2Bridge lv2;
    PpuState s;
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 1) == 1, "sys_process_getpid == 1");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 147) == 79'800'000LL, "sys_time_get_timebase_frequency == 79.8MHz");

    s.gpr[3] = 0x100; // out mutex id addr
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 100) == 0, "sys_mutex_create");
    const uint32_t mtx_id = read_be32(mem.data() + 0x100);
    s.gpr[3] = mtx_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 102) == 0, "sys_mutex_lock");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 103) != 0, "sys_mutex_trylock returns EBUSY");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 104) == 0, "sys_mutex_unlock");

    s.gpr[3] = 0x104; s.gpr[5] = 1; s.gpr[6] = 2;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 90) == 0, "sys_semaphore_create");
    const uint32_t sem_id = read_be32(mem.data() + 0x104);
    s.gpr[3] = sem_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 92) == 0, "sys_semaphore_wait");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 93) != 0, "sys_semaphore_trywait returns EBUSY when 0");
    s.gpr[4] = 1;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 94) == 0, "sys_semaphore_post");

    s.gpr[3] = 65536; s.gpr[5] = 0x108;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 348) == 0, "sys_memory_allocate");
    const uint32_t alloc_addr = read_be32(mem.data() + 0x108);
    CHECK(alloc_addr >= 0x00200000u && (alloc_addr & 0xFFFFu) == 0, "LV2 allocated 64KB-aligned block");
    // 6. Phase 3: LV2 condition variables (105-109) & VFS sys_fs_open/read/write/close (801-804)
    s.gpr[3] = 0x110; s.gpr[4] = mtx_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 105) == 0, "sys_cond_create");
    const uint32_t cond_id = read_be32(mem.data() + 0x110);
    s.gpr[3] = cond_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 108) == 0, "sys_cond_signal");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 107) == 0, "sys_cond_wait");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 106) == 0, "sys_cond_destroy");

    const char* vpath = "/dev_hdd0/test.txt";
    std::memcpy(mem.data() + 0x200, vpath, std::strlen(vpath) + 1);
    const char* payload = "RPCS3-WASM-VFS";
    std::memcpy(mem.data() + 0x240, payload, std::strlen(payload));
    s.gpr[3] = 0x200; s.gpr[4] = 0x42; s.gpr[5] = 0x280; // O_CREAT | O_RDWR
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 801) == 0, "sys_fs_open create");
    const uint32_t fd = read_be32(mem.data() + 0x280);
    s.gpr[3] = fd; s.gpr[4] = 0x240; s.gpr[5] = 14; s.gpr[6] = 0x288;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 803) == 0, "sys_fs_write");
    CHECK(read_be64(mem.data() + 0x288) == 14, "sys_fs_write wrote 14 bytes");
    s.gpr[3] = fd;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 804) == 0, "sys_fs_close");

    // Reopen and read back
    s.gpr[3] = 0x200; s.gpr[4] = 0; s.gpr[5] = 0x280;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 801) == 0, "sys_fs_open read");
    const uint32_t fd2 = read_be32(mem.data() + 0x280);
    s.gpr[3] = fd2; s.gpr[4] = 0x2C0; s.gpr[5] = 32; s.gpr[6] = 0x290;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 802) == 0, "sys_fs_read");
    CHECK(read_be64(mem.data() + 0x290) == 14, "sys_fs_read returned 14 bytes");
    CHECK(std::memcmp(mem.data() + 0x2C0, payload, 14) == 0, "sys_fs_read content matches");
    s.gpr[3] = fd2;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 804) == 0, "sys_fs_close read fd");

    // 7. Phase 3: RSX WGSL structural control flow (IF/ELSE/ENDIF) + DPH/DST/SSG/LIT
    RsxShaderTranslator tr;
    RsxShaderInsn i_if;    i_if.op = RsxShaderOp::IF; i_if.num_src = 1; i_if.src[0].type = RsxSrcRegType::Input; i_if.src[0].index = 1;
    RsxShaderInsn i_dph;   i_dph.op = RsxShaderOp::DPH; i_dph.dst_index = 0; i_dph.num_src = 2;
    RsxShaderInsn i_else;  i_else.op = RsxShaderOp::ELSE;
    RsxShaderInsn i_lit;   i_lit.op = RsxShaderOp::LIT; i_lit.dst_index = 1; i_lit.num_src = 1;
    RsxShaderInsn i_end;   i_end.op = RsxShaderOp::ENDIF; i_end.is_end = true;
    auto cf_res = tr.TranslateIR(RsxShaderStage::Fragment, {i_if, i_dph, i_else, i_lit, i_end}, 0x55AA55AAu);
    CHECK(cf_res.success, "WGSL control flow translation succeeded");
    CHECK(cf_res.wgsl.find("} else {") != std::string::npos, "WGSL contains else block");
    CHECK(cf_res.wgsl.find("vec4<f32>(dot(vec4<f32>(") != std::string::npos, "WGSL contains DPH");
    CHECK(cf_res.wgsl.find("pow(max(") != std::string::npos, "WGSL contains LIT");
}

void test_phase4_parity_and_lv2_threads() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    PpuState s;
    Lv2Bridge lv2;

    // 1. LV2 PPU thread lifecycle: create, join, detach
    s.gpr[3] = 0x300; // out tid ptr
    s.gpr[4] = 0x10000; // entry
    s.gpr[5] = 0x42; // arg
    s.gpr[8] = 1; // joinable
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 52) == 0, "sys_ppu_thread_create joinable");
    const uint64_t tid1 = read_be64(mem.data() + 0x300);
    CHECK(tid1 >= 2, "sys_ppu_thread_create returned valid tid");

    s.gpr[3] = tid1;
    s.gpr[4] = 0x308; // out status ptr
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 44) == 0, "sys_ppu_thread_join");
    CHECK(read_be64(mem.data() + 0x308) == 0, "sys_ppu_thread_join status 0");

    // Second thread detached -> join should fail with CELL_EINVAL
    s.gpr[3] = 0x300; s.gpr[4] = 0x20000; s.gpr[5] = 0; s.gpr[8] = 1;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 52) == 0, "sys_ppu_thread_create #2");
    const uint64_t tid2 = read_be64(mem.data() + 0x300);
    s.gpr[3] = tid2;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 45) == 0, "sys_ppu_thread_detach");
    s.gpr[3] = tid2; s.gpr[4] = 0x308;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 44) != 0, "join detached thread fails");

    // 2. LV2 Event queue lifecycle: create, tryreceive empty (EBUSY), receive empty (EBUSY), destroy
    s.gpr[3] = 0x320; // out eq id
    s.gpr[6] = 16;    // size
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 128) == 0, "sys_event_queue_create");
    const uint32_t eq_id = read_be32(mem.data() + 0x320);
    CHECK(eq_id != 0, "sys_event_queue_create returned non-zero id");
    s.gpr[3] = eq_id;
    s.gpr[4] = 0x340;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 131) != 0, "sys_event_queue_tryreceive empty returns error");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 130) != 0, "sys_event_queue_receive empty returns error");
    s.gpr[3] = eq_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 129) == 0, "sys_event_queue_destroy");

    // 3. LV2 MountFile & read back through sys_fs_open/read/close
    const char* mpath = "/dev_hdd0/boot.bin";
    const std::vector<uint8_t> mdata = {0x7F, 'E', 'L', 'F', 0x02, 0x02, 0x01, 0x66};
    lv2.MountFile(mpath, mdata);
    CHECK(lv2.HasMountedFile(mpath), "Lv2Bridge::MountFile registered file");
    std::memcpy(mem.data() + 0x400, mpath, std::strlen(mpath) + 1);
    s.gpr[3] = 0x400; s.gpr[4] = 0; s.gpr[5] = 0x440;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 801) == 0, "sys_fs_open mounted file");
    const uint32_t fd = read_be32(mem.data() + 0x440);
    s.gpr[3] = fd; s.gpr[4] = 0x480; s.gpr[5] = mdata.size(); s.gpr[6] = 0x448;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 802) == 0, "sys_fs_read mounted file");
    CHECK(read_be64(mem.data() + 0x448) == mdata.size(), "sys_fs_read mounted byte count matches");
    CHECK(std::memcmp(mem.data() + 0x480, mdata.data(), mdata.size()) == 0, "sys_fs_read mounted content matches");
    s.gpr[3] = fd;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 804) == 0, "sys_fs_close mounted fd");

    // 4. Invalid event queue size rejected
    s.gpr[3] = 0x320; s.gpr[6] = 0;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 128) != 0, "sys_event_queue_create size=0 rejected");
}

void test_phase5_event_ports_and_rsx_diagnostics() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    PpuState s;
    Lv2Bridge lv2;

    // 1. Event queue + event port create/connect/send/receive/drain/destroy
    s.gpr[3] = 0x500; s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 128) == 0, "P5 sys_event_queue_create");
    const uint32_t eq_id = read_be32(mem.data() + 0x500);

    s.gpr[3] = 0x504; s.gpr[5] = 0xCAFEBABE11223344ULL;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 138) == 0, "P5 sys_event_port_create");
    const uint32_t port_id = read_be32(mem.data() + 0x504);

    s.gpr[3] = port_id; s.gpr[4] = eq_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 134) == 0, "P5 sys_event_port_connect_local");

    s.gpr[3] = port_id; s.gpr[4] = 0x11; s.gpr[5] = 0x22; s.gpr[6] = 0x33;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 140) == 0, "P5 sys_event_port_send");

    s.gpr[3] = eq_id; s.gpr[4] = 0x520;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 130) == 0, "P5 sys_event_queue_receive");
    CHECK(read_be64(mem.data() + 0x520) == 0xCAFEBABE11223344ULL, "P5 event source matches port name");
    CHECK(read_be64(mem.data() + 0x528) == 0x11 && read_be64(mem.data() + 0x530) == 0x22 && read_be64(mem.data() + 0x538) == 0x33, "P5 event payload matches");

    // Push two events and drain
    CHECK(lv2.PushEvent(eq_id, Lv2Event{1, 2, 3, 4}), "P5 PushEvent #1");
    CHECK(lv2.PushEvent(eq_id, Lv2Event{5, 6, 7, 8}), "P5 PushEvent #2");
    s.gpr[3] = eq_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 133) == 0, "P5 sys_event_queue_drain");
    s.gpr[3] = eq_id; s.gpr[4] = 0x520;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 131) != 0, "P5 queue empty after drain");

    s.gpr[3] = port_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 139) == 0, "P5 sys_event_port_destroy");
    s.gpr[3] = eq_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 129) == 0, "P5 sys_event_queue_destroy");

    // 2. RSX Command Processor records unhandled NV4097 methods instead of ignoring silently
    RsxCommandProcessor cp;
    cp.ProcessMethod(NV4097_SET_DEPTH_TEST_ENABLE, 1);
    cp.ProcessMethod(NV4097_SET_BLEND_ENABLE, 1);
    cp.ProcessMethod(NV4097_SET_SURFACE_FORMAT, 0x108);
    CHECK(cp.UnhandledMethods().empty(), "P5 recognized NV4097 state methods not flagged unhandled");
    cp.ProcessMethod(0x1FF0u, 0x1234u);
    cp.ProcessMethod(0x1FF0u, 0x5678u); // duplicate should deduplicate
    CHECK(cp.UnhandledMethods().size() == 1 && cp.UnhandledMethods()[0] == 0x1FF0u, "P5 unknown NV4097 method recorded once");
}

void test_phase6_vfs_stat_lseek_unlink() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    PpuState s;
    Lv2Bridge lv2;

    const char* path = "/dev_hdd0/seek.bin";
    const std::vector<uint8_t> data = {'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'};
    lv2.MountFile(path, data);
    std::memcpy(mem.data() + 0x600, path, std::strlen(path) + 1);

    // sys_fs_stat (808)
    s.gpr[3] = 0x600; s.gpr[4] = 0x640;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 808) == 0, "P6 sys_fs_stat");
    CHECK(read_be64(mem.data() + 0x640 + 40) == 8, "P6 sys_fs_stat size == 8");

    // sys_fs_open (801)
    s.gpr[3] = 0x600; s.gpr[4] = 0; s.gpr[5] = 0x680;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 801) == 0, "P6 sys_fs_open");
    const uint32_t fd = read_be32(mem.data() + 0x680);

    // sys_fs_fstat (809)
    s.gpr[3] = fd; s.gpr[4] = 0x640;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 809) == 0, "P6 sys_fs_fstat");
    CHECK(read_be64(mem.data() + 0x640 + 40) == 8, "P6 sys_fs_fstat size == 8");

    // sys_fs_lseek (818) SEEK_SET=4
    s.gpr[3] = fd; s.gpr[4] = 4; s.gpr[5] = 0; s.gpr[6] = 0x688;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 818) == 0, "P6 sys_fs_lseek SET");
    CHECK(read_be64(mem.data() + 0x688) == 4, "P6 lseek pos == 4");

    // Read remaining 4 bytes ("EFGH")
    s.gpr[3] = fd; s.gpr[4] = 0x690; s.gpr[5] = 4; s.gpr[6] = 0x698;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 802) == 0, "P6 sys_fs_read after seek");
    CHECK(std::memcmp(mem.data() + 0x690, "EFGH", 4) == 0, "P6 read after seek == EFGH");

    // sys_fs_lseek SEEK_END=-2 -> 6
    s.gpr[3] = fd; s.gpr[4] = static_cast<uint64_t>(-2LL); s.gpr[5] = 2; s.gpr[6] = 0x688;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 818) == 0, "P6 sys_fs_lseek END");
    CHECK(read_be64(mem.data() + 0x688) == 6, "P6 lseek END pos == 6");

    // sys_fs_close (804) & sys_fs_unlink (814)
    s.gpr[3] = fd;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 804) == 0, "P6 sys_fs_close");
    s.gpr[3] = 0x600;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 814) == 0, "P6 sys_fs_unlink");
    CHECK(!lv2.HasMountedFile(path), "P6 file removed after unlink");
}

void test_phase7_upstream_fp_spu_and_threads() {
    // 1. PPU FPU upstream ops: FRES, FRE, FRSQRTE, FCTIW, FCTID, MFFS, MTFSF
    PpuInterpreter ppu(256 * 1024);
    auto enc_a = [](uint32_t op, uint32_t frt, uint32_t fra, uint32_t frb, uint32_t frc, uint32_t xo5) {
        return (op << 26) | (frt << 21) | (fra << 16) | (frb << 11) | (frc << 6) | (xo5 << 1);
    };
    auto enc_x = [](uint32_t op, uint32_t frt, uint32_t fra, uint32_t frb, uint32_t xo) {
        return (op << 26) | (frt << 21) | (fra << 16) | (frb << 11) | (xo << 1);
    };

    ppu.State().fpr[1] = 4.0;
    ppu.State().fpr[2] = 9.0;
    ppu.WriteBe32(0x100, enc_a(59, 3, 0, 1, 0, 24)); // FRES f3, f1 (1/4 = 0.25)
    ppu.WriteBe32(0x104, enc_a(63, 4, 0, 1, 0, 24)); // FRE f4, f1 (1/4 = 0.25)
    ppu.WriteBe32(0x108, enc_a(63, 5, 0, 2, 0, 26)); // FRSQRTE f5, f2 (1/3)
    ppu.State().fpr[6] = 2.6;
    ppu.WriteBe32(0x10C, enc_x(63, 7, 0, 6, 14));    // FCTIW f7, f6 -> 3
    ppu.WriteBe32(0x110, enc_x(63, 8, 0, 6, 814));   // FCTID f8, f6 -> 3
    ppu.State().fpscr = 0x12340000u;
    ppu.WriteBe32(0x114, enc_x(63, 9, 0, 0, 583));   // MFFS f9
    ppu.State().fpr[10] = 0.0;
    uint64_t new_fpscr = 0x0000ABCDULL;
    std::memcpy(&ppu.State().fpr[10], &new_fpscr, sizeof(new_fpscr));
    ppu.WriteBe32(0x118, (63u << 26) | (0x0Fu << 17) | (10u << 11) | (711u << 1)); // MTFSF lower 16 bits
    ppu.State().cia = 0x100;
    CHECK(ppu.Run(7) == 7, "P7 executed 7 PPU FPU instructions");
    CHECK(std::fabs(ppu.State().fpr[3] - 0.25) < 1e-6, "P7 FRES 1/4 == 0.25");
    CHECK(std::fabs(ppu.State().fpr[4] - 0.25) < 1e-12, "P7 FRE 1/4 == 0.25");
    CHECK(std::fabs(ppu.State().fpr[5] - (1.0 / 3.0)) < 1e-12, "P7 FRSQRTE 1/sqrt(9) == 1/3");
    uint64_t iw_bits = 0, id_bits = 0, mffs_bits = 0;
    std::memcpy(&iw_bits, &ppu.State().fpr[7], 8);
    std::memcpy(&id_bits, &ppu.State().fpr[8], 8);
    std::memcpy(&mffs_bits, &ppu.State().fpr[9], 8);
    CHECK(static_cast<int32_t>(iw_bits) == 3, "P7 FCTIW(2.6) == 3");
    CHECK(static_cast<int64_t>(id_bits) == 3, "P7 FCTID(2.6) == 3");
    CHECK((mffs_bits & 0xFFFFFFFFu) == 0x12340000u, "P7 MFFS read FPSCR");
    CHECK(ppu.State().fpscr == 0x1234ABCDu, "P7 MTFSF masked update FPSCR");

    // 2. SPU upstream ops: ABSDB, AVGB, GBH, GBB, CGTB, CLGTB, CEQB, CNTB, FESD, FRDS
    SpuInterpreter spu;
    spu.State().gpr[1] = V128{};
    spu.State().gpr[2] = V128{};
    spu.State().gpr[1].u8[0] = 10; spu.State().gpr[2].u8[0] = 25;
    spu.State().gpr[1].u8[1] = 0xFF; spu.State().gpr[2].u8[1] = 1;
    spu.State().gpr[1].u8[2] = 0x0F; spu.State().gpr[2].u8[2] = 0x0F;
    spu.State().gpr[3].u16[0] = 1; spu.State().gpr[3].u16[2] = 1;
    spu.State().gpr[4].f32[1] = 3.5f; spu.State().gpr[4].f32[3] = -2.25f;

    spu.WriteLsBe32(0x00, encode_spu_rr(0x053u, 10, 1, 2)); // ABSDB
    spu.WriteLsBe32(0x04, encode_spu_rr(0x0D3u, 11, 1, 2)); // AVGB
    spu.WriteLsBe32(0x08, encode_spu_rr(0x1B1u, 12, 3, 0)); // GBH
    spu.WriteLsBe32(0x0C, encode_spu_rr(0x1B2u, 13, 1, 0)); // GBB
    spu.WriteLsBe32(0x10, encode_spu_rr(0x250u, 14, 1, 2)); // CGTB (signed)
    spu.WriteLsBe32(0x14, encode_spu_rr(0x2D0u, 15, 1, 2)); // CLGTB (unsigned)
    spu.WriteLsBe32(0x18, encode_spu_rr(0x3D0u, 16, 1, 2)); // CEQB
    spu.WriteLsBe32(0x1C, encode_spu_rr(0x2B4u, 17, 1, 0)); // CNTB
    spu.WriteLsBe32(0x20, encode_spu_rr(0x3B8u, 18, 4, 0)); // FESD
    spu.WriteLsBe32(0x24, encode_spu_rr(0x3B9u, 19, 18, 0)); // FRDS
    spu.State().pc = 0;
    CHECK(spu.Run(10) == 10, "P7 executed 10 SPU upstream ops");
    CHECK(spu.State().gpr[10].u8[0] == 15, "P7 SPU ABSDB |10-25|==15");
    CHECK(spu.State().gpr[11].u8[0] == 18, "P7 SPU AVGB (10+25+1)>>1==18");
    CHECK(spu.State().gpr[12].u32[0] == 0x5u, "P7 SPU GBH == 0b0101");
    CHECK(spu.State().gpr[13].u32[0] == 0x6u, "P7 SPU GBB == 0b0110");
    CHECK(spu.State().gpr[14].u8[1] == 0x00u, "P7 SPU CGTB signed (-1 > 1) is false");
    CHECK(spu.State().gpr[15].u8[1] == 0xFFu, "P7 SPU CLGTB unsigned (255 > 1) is true");
    CHECK(spu.State().gpr[16].u8[2] == 0xFFu, "P7 SPU CEQB (0x0F == 0x0F) is true");
    CHECK(spu.State().gpr[17].u8[1] == 8 && spu.State().gpr[17].u8[2] == 4, "P7 SPU CNTB popcount");
    CHECK(spu.State().gpr[18].f64[0] == 3.5 && spu.State().gpr[18].f64[1] == -2.25, "P7 SPU FESD");
    CHECK(spu.State().gpr[19].f32[1] == 3.5f && spu.State().gpr[19].f32[3] == -2.25f, "P7 SPU FRDS");

    // 3. Real concurrent multi-threaded PPU execution (when compiled with -pthread)
#ifdef __EMSCRIPTEN_PTHREADS__
    std::atomic<uint64_t> total_insns{0};
    auto worker = [&](uint64_t init_r3, uint64_t* out_r3) {
        PpuInterpreter local_ppu(64 * 1024);
        local_ppu.State().gpr[3] = init_r3;
        local_ppu.WriteBe32(0x100, encode_d_form(14, 3, 3, 1)); // addi r3, r3, 1
        local_ppu.WriteBe32(0x104, (18u << 26) | (0x03FFFFFCu & static_cast<uint32_t>(-4))); // b -4
        local_ppu.State().cia = 0x100;
        total_insns.fetch_add(local_ppu.Run(10000));
        *out_r3 = local_ppu.State().gpr[3];
    };
    uint64_t r_a = 0, r_b = 0;
    std::thread t1(worker, 100, &r_a);
    std::thread t2(worker, 200, &r_b);
    t1.join();
    t2.join();
    CHECK(total_insns.load() == 20000, "P7 Pthreads concurrent 2x PPU ran 20000 total insns");
    CHECK(r_a == 5100 && r_b == 5200, "P7 Pthreads concurrent 2x PPU produced exact GPR results");
#else
    CHECK(true, "P7 Single-thread build skips std::thread spawn (expected)");
#endif
}

void run_cpu_benchmarks() {
    MemoryBudget::Instance().Reset();
    PpuInterpreter ppu(256 * 1024);
    // Tight 2-instruction loop: addi r3, r3, 1; b -4 (counter check externally via Run(N))
    ppu.WriteBe32(0x100, encode_d_form(14, 3, 3, 1));
    ppu.WriteBe32(0x104, (18u << 26) | (0x03FFFFFCu & static_cast<uint32_t>(-4)));
    ppu.State().cia = 0x100;
    const uint64_t kIters = 1'000'000;
    auto t0 = std::chrono::steady_clock::now();
    const uint64_t ran = ppu.Run(kIters);
    auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double mips = ms > 0.0 ? (static_cast<double>(ran) / (ms * 1000.0)) : 0.0;
    std::printf("[BENCH] PPU Interpreter: %llu insns in %.2f ms (%.2f MIPS, cache hits=%llu)\n",
                static_cast<unsigned long long>(ran), ms, mips,
                static_cast<unsigned long long>(ppu.State().decode_cache_hits));

    SpuInterpreter spu;
    spu.WriteLsBe32(0x00, encode_spu_rr(0x0C0u, 5, 3, 4)); // A r5, r3, r4
    spu.WriteLsBe32(0x04, (0x64u << 23) | (0xFFFFu << 7));  // BR -4
    spu.State().pc = 0;
    auto t2 = std::chrono::steady_clock::now();
    const uint64_t sran = spu.Run(kIters);
    auto t3 = std::chrono::steady_clock::now();
    const double sms = std::chrono::duration<double, std::milli>(t3 - t2).count();
    const double smips = sms > 0.0 ? (static_cast<double>(sran) / (sms * 1000.0)) : 0.0;
    std::printf("[BENCH] SPU Interpreter: %llu insns in %.2f ms (%.2f MIPS)\n",
                static_cast<unsigned long long>(sran), sms, smips);
}

void test_phase7b_lv2_deadlock_prio_and_rsx_bridge() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    PpuState s;
    Lv2Bridge lv2;

    // 1. PPU thread create, start, set/get priority, get_join_state, exit
    s.gpr[3] = 0x700; s.gpr[4] = 0x10000; s.gpr[5] = 0x99; s.gpr[6] = 1001; s.gpr[8] = 1;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 52) == 0, "P7b sys_ppu_thread_create");
    const uint64_t tid = read_be64(mem.data() + 0x700);
    s.gpr[3] = tid;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 53) == 0, "P7b sys_ppu_thread_start");
    s.gpr[3] = tid; s.gpr[4] = 500;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 47) == 0, "P7b sys_ppu_thread_set_priority");
    s.gpr[3] = tid; s.gpr[4] = 0x708;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 48) == 0, "P7b sys_ppu_thread_get_priority");
    CHECK(read_be32(mem.data() + 0x708) == 500u, "P7b priority updated to 500");
    s.gpr[3] = 0x70C;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 46) == 0, "P7b sys_ppu_thread_get_join_state");
    CHECK(read_be32(mem.data() + 0x70C) == 1u, "P7b join state is joinable");

    // 2. Non-recursive mutex deadlock detection (CELL_EDEADLK = 0x80010008)
    s.gpr[3] = 0x710;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 100) == 0, "P7b sys_mutex_create");
    const uint32_t mtx = read_be32(mem.data() + 0x710);
    s.gpr[3] = mtx;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 102) == 0, "P7b sys_mutex_lock #1");
    const int64_t deadlk = lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 102);
    CHECK(deadlk == static_cast<int64_t>(0x80010008LL), "P7b self-lock returns CELL_EDEADLK");
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 104) == 0, "P7b sys_mutex_unlock");

    // 3. _sys_ppu_thread_exit (41) halts guest PPU state
    s.gpr[3] = 7;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 41) == 0, "P7b _sys_ppu_thread_exit");
    CHECK(s.trap_reason == PpuTrapReason::Halted && s.trap_info == 7u, "P7b thread exit sets Halted + exit code");
}

void test_phase8_lv2_blocking_sync_and_audio_tone() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    PpuState s;
    Lv2Bridge lv2;
    Lv2Bridge::SetCurrentThreadId(1);

    // 1. AudioBridge::PushTestTone emits non-silent stereo sine wave
    AudioBridge audio(1024);
    CHECK(audio.PushTestTone(440.0f, 256, 0.25f) == 256, "P8 PushTestTone pushed 256 frames");
    std::vector<float> pcm(256 * 2, 0.0f);
    CHECK(audio.PullFrames(pcm.data(), 256) == 256, "P8 PullFrames read 256 frames");
    float peak = 0.0f;
    for (float v : pcm) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.1f && peak <= 0.26f, "P8 PCM sine wave peak in valid range");

    // 2. Bounded timeout returns CELL_ETIMEDOUT (0x8001000B) on empty event queue
    s.gpr[3] = 0x800; s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 128) == 0, "P8 eq create");
    const uint32_t eq_id = read_be32(mem.data() + 0x800);
    s.gpr[3] = eq_id; s.gpr[4] = 0x820; s.gpr[5] = 10'000; // 10ms timeout
    const int64_t trc = lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 130);
    CHECK(trc == static_cast<int64_t>(0x8001000BLL), "P8 event_queue_receive times out with CELL_ETIMEDOUT");

    // 3. Semaphore wait times out when count == 0
    s.gpr[3] = 0x804; s.gpr[5] = 0; s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 90) == 0, "P8 sem create count=0");
    const uint32_t sem_id = read_be32(mem.data() + 0x804);
    s.gpr[3] = sem_id; s.gpr[4] = 10'000;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 92) == static_cast<int64_t>(0x8001000BLL), "P8 sem_wait times out");

#ifdef __EMSCRIPTEN_PTHREADS__
    // 4. Real cross-thread blocking event_queue_receive woken by event_port_send
    s.gpr[3] = 0x808; s.gpr[5] = 0xABCDEF01ULL;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 138) == 0, "P8 port create");
    const uint32_t port_id = read_be32(mem.data() + 0x808);
    s.gpr[3] = port_id; s.gpr[4] = eq_id;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 134) == 0, "P8 port connect");

    std::atomic<int64_t> recv_rc{-1};
    std::thread waiter([&]() {
        Lv2Bridge::SetCurrentThreadId(2);
        PpuState ws;
        ws.gpr[3] = eq_id; ws.gpr[4] = 0x840; ws.gpr[5] = 500'000; // 500ms timeout
        recv_rc.store(lv2.HandleSyscall(ws, mem.data(), static_cast<uint32_t>(mem.size()), 130));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    s.gpr[3] = port_id; s.gpr[4] = 0x4242; s.gpr[5] = 0; s.gpr[6] = 0;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 140) == 0, "P8 port send wakes waiter");
    waiter.join();
    CHECK(recv_rc.load() == 0 && read_be64(mem.data() + 0x848) == 0x4242ULL, "P8 waiter received event from sender thread");

    // 5. Real cross-thread mutex contention with distinct TIDs
    s.gpr[3] = 0x80C;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 100) == 0, "P8 mutex create");
    const uint32_t mtx_id = read_be32(mem.data() + 0x80C);
    std::atomic<int> shared_counter{0};
    auto worker = [&](uint64_t tid) {
        Lv2Bridge::SetCurrentThreadId(tid);
        PpuState ts;
        for (int i = 0; i < 50; ++i) {
            ts.gpr[3] = mtx_id; ts.gpr[4] = 500'000;
            if (lv2.HandleSyscall(ts, mem.data(), static_cast<uint32_t>(mem.size()), 102) == 0) {
                shared_counter.fetch_add(1);
                lv2.HandleSyscall(ts, mem.data(), static_cast<uint32_t>(mem.size()), 104);
            }
        }
    };
    std::thread t1(worker, 10), t2(worker, 11);
    t1.join();
    t2.join();
    CHECK(shared_counter.load() == 100, "P8 2-thread LV2 mutex contention reached 100");
    Lv2Bridge::SetCurrentThreadId(1);
#endif
}

void test_phase9_guest_ppu_threads_and_shared_mem() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);
    Lv2Bridge lv2;
    Lv2Bridge::SetCurrentThreadId(1);

    // Wire real guest PPU thread runner attached to shared guest memory (zero copy).
    lv2.SetGuestThreadRunner([&lv2](uint64_t tid, uint64_t entry, uint64_t arg,
                                    uint32_t stack_top, uint8_t* m, uint32_t msz) -> uint64_t {
        PpuInterpreter tppu(0);
        tppu.AttachExternalMemory(m, msz);
        tppu.State().cia = static_cast<uint32_t>(entry);
        tppu.State().gpr[1] = stack_top;
        tppu.State().gpr[3] = arg;
        tppu.SetSyscallHandler([&lv2, m, msz, tid](PpuState& st, uint64_t num) -> int64_t {
            Lv2Bridge::SetCurrentThreadId(tid);
            return lv2.HandleSyscall(st, m, msz, num);
        });
        tppu.Run(1000);
        return tppu.State().trap_reason == PpuTrapReason::Halted
            ? static_cast<uint64_t>(tppu.State().trap_info)
            : tppu.State().gpr[3];
    });

    // Guest thread A @ 0x1000: addi r4, r3, 100; addi r5, r0, 0x900; stw r4, 0(r5);
    //                          addi r3, r4, 0; addi r11, r0, 41 (_sys_ppu_thread_exit); sc
    write_be32(mem.data() + 0x1000, encode_d_form(14, 4, 3, 100));
    write_be32(mem.data() + 0x1004, encode_d_form(14, 5, 0, 0x900));
    write_be32(mem.data() + 0x1008, encode_d_form(36, 4, 5, 0));     // STW r4, 0(r5)
    write_be32(mem.data() + 0x100C, encode_d_form(14, 3, 4, 0));     // r3 = r4
    write_be32(mem.data() + 0x1010, encode_d_form(14, 11, 0, 41));   // SYS_PPU_THREAD_EXIT
    write_be32(mem.data() + 0x1014, (17u << 26) | 2u);               // SC

    // Guest thread B @ 0x2000: addi r4, r3, 200; addi r5, r0, 0x904; stw r4, 0(r5);
    //                          addi r3, r4, 0; addi r11, r0, 41; sc
    write_be32(mem.data() + 0x2000, encode_d_form(14, 4, 3, 200));
    write_be32(mem.data() + 0x2004, encode_d_form(14, 5, 0, 0x904));
    write_be32(mem.data() + 0x2008, encode_d_form(36, 4, 5, 0));
    write_be32(mem.data() + 0x200C, encode_d_form(14, 3, 4, 0));
    write_be32(mem.data() + 0x2010, encode_d_form(14, 11, 0, 41));
    write_be32(mem.data() + 0x2014, (17u << 26) | 2u);

    PpuState s;
    // Create & start thread A (arg = 5 -> expected 105)
    s.gpr[3] = 0x910; s.gpr[4] = 0x1000; s.gpr[5] = 5; s.gpr[6] = 1000; s.gpr[7] = 0x10000; s.gpr[8] = 1;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 52) == 0, "P9 create guest thread A");
    const uint64_t tidA = read_be64(mem.data() + 0x910);

    // Create & start thread B (arg = 7 -> expected 207)
    s.gpr[3] = 0x918; s.gpr[4] = 0x2000; s.gpr[5] = 7; s.gpr[6] = 1000; s.gpr[7] = 0x10000; s.gpr[8] = 1;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 52) == 0, "P9 create guest thread B");
    const uint64_t tidB = read_be64(mem.data() + 0x918);

    s.gpr[3] = tidA;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 53) == 0, "P9 start guest thread A");
    s.gpr[3] = tidB;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 53) == 0, "P9 start guest thread B");

    // Join both guest threads
    s.gpr[3] = tidA; s.gpr[4] = 0x920;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 44) == 0, "P9 join guest thread A");
    s.gpr[3] = tidB; s.gpr[4] = 0x928;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 44) == 0, "P9 join guest thread B");

    CHECK(read_be64(mem.data() + 0x920) == 105ULL, "P9 guest thread A exit status == 105");
    CHECK(read_be64(mem.data() + 0x928) == 207ULL, "P9 guest thread B exit status == 207");
    CHECK(read_be32(mem.data() + 0x900) == 105u, "P9 guest thread A wrote 105 to shared mem");
    CHECK(read_be32(mem.data() + 0x904) == 207u, "P9 guest thread B wrote 207 to shared mem");
    CHECK(lv2.ActiveGuestThreadCount() == 0, "P9 all guest thread workers cleaned up");
}

void test_phase10_prx_hle_and_spu_groups() {
    std::vector<uint8_t> mem(4 * 1024 * 1024, 0);

    // 1. PRX Loader rejects encrypted SPRX/SELF explicitly
    PrxLoader loader;
    std::vector<uint8_t> fake_self(128, 0);
    fake_self[0] = 'S'; fake_self[1] = 'C'; fake_self[2] = 'E'; fake_self[3] = 0;
    auto self_res = loader.LoadModule(mem.data(), static_cast<uint32_t>(mem.size()), 0x100000,
                                      fake_self.data(), fake_self.size(), "test.sprx");
    CHECK(!self_res.success && self_res.is_encrypted_self, "P10 PrxLoader rejects encrypted SPRX/SELF");

    // 2. Construct minimal valid unencrypted big-endian ELF64 PRX (ET_SCE_PPURELOCATABLEEXEC = 0xFFA4)
    //    with 1 PT_LOAD segment (4 bytes) and 1 SHT_RELA (R_PPC64_RELATIVE) relocating load_base + 0x1234.
    std::vector<uint8_t> prx(512, 0);
    prx[0] = 0x7F; prx[1] = 'E'; prx[2] = 'L'; prx[3] = 'F';
    prx[4] = 2; prx[5] = 2; prx[6] = 1; // ELF64 big-endian
    write_be16(prx.data() + 16, 0xFFA4u); // ET_SCE_PPURELOCATABLEEXEC
    write_be16(prx.data() + 18, 21u);     // EM_PPC64
    write_be32(prx.data() + 20, 1u);
    write_be64(prx.data() + 32, 64u);     // e_phoff
    write_be64(prx.data() + 40, 128u);    // e_shoff
    write_be16(prx.data() + 52, 64u);     // e_ehsize
    write_be16(prx.data() + 54, 56u);     // e_phentsize
    write_be16(prx.data() + 56, 1u);      // e_phnum
    write_be16(prx.data() + 58, 64u);     // e_shentsize
    write_be16(prx.data() + 60, 2u);      // e_shnum (NULL + RELA)
    write_be16(prx.data() + 62, 0u);

    // Program header: PT_LOAD @ file 0x140 -> vaddr 0, filesz=16, memsz=16
    write_be32(prx.data() + 64 + 0, 1u);
    write_be64(prx.data() + 64 + 8, 0x140u);
    write_be64(prx.data() + 64 + 16, 0u);
    write_be64(prx.data() + 64 + 32, 16u);
    write_be64(prx.data() + 64 + 40, 16u);

    // Section header #1: SHT_RELA @ file 0x180, size=24
    write_be32(prx.data() + 128 + 64 + 4, 4u);    // SHT_RELA
    write_be64(prx.data() + 128 + 64 + 24, 0x180u);
    write_be64(prx.data() + 128 + 64 + 32, 24u);

    // Rela entry: r_offset=0, r_type=R_PPC64_RELATIVE (22), r_addend=0x1234
    write_be64(prx.data() + 0x180 + 0, 0u);
    write_be64(prx.data() + 0x180 + 8, 22u);
    write_be64(prx.data() + 0x180 + 16, 0x1234u);

    auto load_res = loader.LoadModule(mem.data(), static_cast<uint32_t>(mem.size()), 0x100000,
                                      prx.data(), prx.size(), "homebrew.prx");
    CHECK(load_res.success && load_res.handle == 1, "P10 PrxLoader loaded unencrypted PRX");
    CHECK(load_res.module.relocs.applied == 1, "P10 R_PPC64_RELATIVE relocation applied");
    CHECK(read_be64(mem.data() + 0x100000) == 0x101234ULL, "P10 relocated 64-bit value matches load_base + addend");
    CHECK(loader.UnloadModule(load_res.handle, mem.data(), static_cast<uint32_t>(mem.size())), "P10 UnloadModule succeeded");
    CHECK(read_be64(mem.data() + 0x100000) == 0ULL && loader.LoadedModuleCount() == 0, "P10 UnloadModule zeroed mapped bytes");

    // 3. HLE NID Registry resolution & unresolved diagnostic log
    HleModuleRegistry hle;
    hle.RegisterFunction("sysPrxForUser", 0xAABBCCDDu, "test_fn",
                         [](uint64_t a, uint64_t b, uint64_t, uint64_t) -> int64_t { return static_cast<int64_t>(a + b); });
    bool resolved = false;
    CHECK(hle.Invoke("sysPrxForUser", 0xAABBCCDDu, 10, 32, 0, 0, resolved) == 42 && resolved, "P10 HLE NID invoke resolved");
    CHECK(hle.Invoke("sysPrxForUser", 0xDEADBEEFu, 0, 0, 0, 0, resolved) != 0 && !resolved, "P10 HLE missing NID returns error");
    CHECK(hle.UnresolvedLog().size() == 1, "P10 unresolved NID recorded in diagnostic log");

    // 4. LV2 SPU Thread Group create/start/join/destroy (170, 173, 178, 171)
    Lv2Bridge lv2;
    PpuState s;
    s.gpr[3] = 0xA00; s.gpr[4] = 2; s.gpr[5] = 100;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 170) == 0, "P10 sys_spu_thread_group_create");
    const uint32_t gid = read_be32(mem.data() + 0xA00);
    s.gpr[3] = gid;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 173) == 0, "P10 sys_spu_thread_group_start");
    s.gpr[3] = gid; s.gpr[4] = 0xA04; s.gpr[5] = 0xA08;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 178) == 0, "P10 sys_spu_thread_group_join");
    CHECK(read_be32(mem.data() + 0xA04) == 1u, "P10 SPU group join cause == GROUP_EXIT");
    s.gpr[3] = gid;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 171) == 0, "P10 sys_spu_thread_group_destroy");
    // Invalid SPU group size (> 6) rejected
    s.gpr[3] = 0xA00; s.gpr[4] = 9; s.gpr[5] = 100;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 170) != 0, "P10 invalid SPU group size rejected");
}

static void test_phase12_spu_thread_groups_and_mfc() {
    std::vector<uint8_t> mem(2u * 1024u * 1024u, 0);
    Lv2Bridge lv2;
    PpuState s;

    // 1. Create SPU thread group with 2 threads
    s.gpr[3] = 0x1000; s.gpr[4] = 2; s.gpr[5] = 100;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 170) == 0,
          "P12 sys_spu_thread_group_create (2 threads)");
    const uint32_t gid = read_be32(mem.data() + 0x1000);

    // Prepare sys_spu_image (entry_point at offset +4) and sys_spu_thread_argument (4x u64)
    write_be32(mem.data() + 0x1100 + 4, 0x0000u);
    write_be64(mem.data() + 0x1200 + 0, 0x0000002000000000ULL); // arg0 = 32 in w[0]
    write_be64(mem.data() + 0x1200 + 8, 0x0000000500000000ULL); // arg1 = 5 in w[0]

    // Initialize SPU thread A
    s.gpr[3] = 0x1004; s.gpr[4] = gid; s.gpr[5] = 0; s.gpr[6] = 0x1100; s.gpr[7] = 0; s.gpr[8] = 0x1200;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 172) == 0,
          "P12 sys_spu_thread_initialize A");
    const uint32_t tid_a = read_be32(mem.data() + 0x1004);

    // Initialize SPU thread B
    s.gpr[3] = 0x1008; s.gpr[4] = gid; s.gpr[5] = 1; s.gpr[6] = 0x1100; s.gpr[7] = 0; s.gpr[8] = 0;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 172) == 0,
          "P12 sys_spu_thread_initialize B");
    const uint32_t tid_b = read_be32(mem.data() + 0x1008);
    CHECK(tid_a != tid_b && lv2.GetSpuInterpreter(tid_a) != nullptr && lv2.GetSpuInterpreter(tid_b) != nullptr,
          "P12 independent SpuInterpreter instances allocated per thread");

    // Third initialize must fail because group capacity == 2
    s.gpr[3] = 0x100C; s.gpr[4] = gid; s.gpr[5] = 2; s.gpr[6] = 0x1100; s.gpr[7] = 0; s.gpr[8] = 0;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 172) != 0,
          "P12 SPU thread initialize rejects exceeding group capacity");

    // Load real SPU programs via sys_spu_thread_write_ls (181)
    auto spu_ai = [](uint32_t rt, uint32_t ra, int32_t i10) -> uint32_t {
        return (0x1Cu << 24) | ((static_cast<uint32_t>(i10) & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    auto spu_stqd = [](uint32_t rt, uint32_t ra, int32_t byte_off) -> uint32_t {
        return (0x24u << 24) | ((static_cast<uint32_t>(byte_off >> 4) & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    auto spu_stop = [](uint32_t code) -> uint32_t {
        return code & 0x3FFFu;
    };

    // Thread A: AI r3, r3, 10 (32+10=42); STQD r3, 0x100(r0); STOP 0x11
    s.gpr[3] = tid_a; s.gpr[4] = 0x0000; s.gpr[5] = spu_ai(3, 3, 10); s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 181) == 0, "P12 write_ls A[0]");
    s.gpr[3] = tid_a; s.gpr[4] = 0x0004; s.gpr[5] = spu_stqd(3, 0, 0x100); s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 181) == 0, "P12 write_ls A[1]");
    s.gpr[3] = tid_a; s.gpr[4] = 0x0008; s.gpr[5] = spu_stop(0x11); s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 181) == 0, "P12 write_ls A[2]");

    // Thread B: STOP 0x22
    s.gpr[3] = tid_b; s.gpr[4] = 0x0000; s.gpr[5] = spu_stop(0x22); s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 181) == 0, "P12 write_ls B[0]");

    // Bounds check on write_ls / read_ls
    s.gpr[3] = tid_a; s.gpr[4] = kSpuLocalStoreSize; s.gpr[5] = 0x1234; s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 181) != 0,
          "P12 write_ls rejects out-of-bounds LS address");

    // 2. MFC DMA GET between main memory and SPU thread A Local Store
    write_be32(mem.data() + 0x2000, 0xCAFEBABEu);
    MfcCommand get_cmd{};
    get_cmd.lsa = 0x200u; get_cmd.ea_low = 0x2000u; get_cmd.size = 16u; get_cmd.tag = 1u; get_cmd.cmd = MFC_GET_CMD;
    CHECK(lv2.GetSpuInterpreter(tid_a)->ExecuteMfcDma(get_cmd), "P12 MFC_GET_CMD succeeded");
    s.gpr[3] = tid_a; s.gpr[4] = 0x200u; s.gpr[5] = 0x1300; s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 182) == 0, "P12 read_ls after MFC_GET");
    CHECK(static_cast<uint32_t>(read_be64(mem.data() + 0x1300)) == 0xCAFEBABEu, "P12 MFC_GET transferred exact bytes");

    // 3. Start & Join SPU Thread Group (real Pthreads workers when enabled, cooperative on ST)
    s.gpr[3] = gid;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 173) == 0,
          "P12 sys_spu_thread_group_start");
    s.gpr[3] = gid; s.gpr[4] = 0x1400; s.gpr[5] = 0x1404;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 178) == 0,
          "P12 sys_spu_thread_group_join");
    CHECK(read_be32(mem.data() + 0x1400) == 1u, "P12 SPU group join cause == GROUP_EXIT");
    CHECK(lv2.ActiveSpuWorkerCount() == 0, "P12 zero leaked SPU workers after join");

    // Verify per-thread exit status via sys_spu_thread_get_exit_status (165)
    s.gpr[3] = tid_a; s.gpr[4] = 0x1410;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 165) == 0 &&
          read_be32(mem.data() + 0x1410) == 0x11u, "P12 SPU thread A exit status == 0x11");
    s.gpr[3] = tid_b; s.gpr[4] = 0x1414;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 165) == 0 &&
          read_be32(mem.data() + 0x1414) == 0x22u, "P12 SPU thread B exit status == 0x22");

    // Verify thread A computed 32 + 10 = 42 and stored to LS 0x100
    s.gpr[3] = tid_a; s.gpr[4] = 0x100; s.gpr[5] = 0x1420; s.gpr[6] = 4;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 182) == 0 &&
          static_cast<uint32_t>(read_be64(mem.data() + 0x1420)) == 42u, "P12 SPU thread A computed 42 via AI+STQD");

    // MFC_PUT computed result back to PPU main memory
    MfcCommand put_cmd{};
    put_cmd.lsa = 0x100u; put_cmd.ea_low = 0x2100u; put_cmd.size = 16u; put_cmd.tag = 1u; put_cmd.cmd = MFC_PUT_CMD;
    CHECK(lv2.GetSpuInterpreter(tid_a)->ExecuteMfcDma(put_cmd), "P12 MFC_PUT_CMD succeeded");
    CHECK(read_be32(mem.data() + 0x2100) == 42u, "P12 MFC_PUT wrote SPU result 42 to PPU main memory");

    // Out-of-bounds MFC DMA fault check
    MfcCommand bad_cmd = get_cmd;
    bad_cmd.ea_low = static_cast<uint32_t>(mem.size()); // out of bounds
    CHECK(!lv2.GetSpuInterpreter(tid_a)->ExecuteMfcDma(bad_cmd), "P12 MFC DMA rejects out-of-bounds EA");

    // Clean destroy
    s.gpr[3] = gid;
    CHECK(lv2.HandleSyscall(s, mem.data(), static_cast<uint32_t>(mem.size()), 171) == 0,
          "P12 sys_spu_thread_group_destroy cleans up group & threads");
}

static void test_phase13_full_runtime_integration() {
    // 1. Initialize core subsystems (PPU mem, LV2, RSX, Audio, PRX, HLE)
    PpuInterpreter ppu(2u * 1024u * 1024u);
    Lv2Bridge lv2;
    rsx::RsxWebGpuBackend rsx;
    rsx::RsxCapabilityReport caps;
    caps.webgpu_available = false; // CPU/command-processor integration without browser GPU
    rsx.Initialize(caps);
    AudioBridge audio;
    audio.SetOutputSampleRate(48000);
    PrxLoader prx_loader;
    HleModuleRegistry hle;

    uint8_t* mem = ppu.MemoryData();
    const uint32_t mem_sz = ppu.MemorySize();

    // 2. Build minimal unencrypted PPC64 PRX with PT_LOAD, .shstrtab, .strtab, .symtab (module_start, module_stop)
    std::vector<uint8_t> prx(0x300, 0);
    prx[0] = 0x7F; prx[1] = 'E'; prx[2] = 'L'; prx[3] = 'F';
    prx[4] = 2; prx[5] = 2; prx[6] = 1; // 64-bit MSB v1
    write_be16(prx.data() + 16, 0xFFA4u); // ET_SCE_PPURELOCATABLEEXEC
    write_be16(prx.data() + 18, 21u);     // EM_PPC64
    write_be32(prx.data() + 20, 1u);
    write_be64(prx.data() + 32, 64u);     // e_phoff
    write_be64(prx.data() + 40, 128u);    // e_shoff
    write_be16(prx.data() + 54, 56u);     // e_phentsize
    write_be16(prx.data() + 56, 1u);      // e_phnum
    write_be16(prx.data() + 58, 64u);     // e_shentsize
    write_be16(prx.data() + 60, 3u);      // e_shnum (NULL, .symtab, .strtab)
    write_be16(prx.data() + 62, 0u);

    // PT_LOAD segment at file offset 0x200, size 0x40, vaddr 0
    write_be32(prx.data() + 64 + 0, 1u);
    write_be64(prx.data() + 64 + 8, 0x200u);
    write_be64(prx.data() + 64 + 32, 0x40u);
    write_be64(prx.data() + 64 + 40, 0x40u);
    write_be32(mem + 0x0, 0); // clear destination
    write_be32(prx.data() + 0x200, 0x60000000u); // PPC NOP

    // SHDR[1]: .symtab (type=2, offset=0x240, size=48 (2 syms), sh_link=2)
    write_be32(prx.data() + 128 + 64 + 4, 2u);
    write_be64(prx.data() + 128 + 64 + 24, 0x240u);
    write_be64(prx.data() + 128 + 64 + 32, 48u);
    write_be32(prx.data() + 128 + 64 + 40, 2u);

    // SHDR[2]: .strtab (type=3, offset=0x280, size=32)
    write_be32(prx.data() + 128 + 128 + 4, 3u);
    write_be64(prx.data() + 128 + 128 + 24, 0x280u);
    write_be64(prx.data() + 128 + 128 + 32, 32u);
    std::memcpy(prx.data() + 0x281, "module_start", 12);
    std::memcpy(prx.data() + 0x28E, "module_stop", 11);

    // sym[0]: module_start (STB_GLOBAL=1, shndx=1, value=0x0)
    write_be32(prx.data() + 0x240 + 0, 1u);
    prx[0x240 + 4] = (1u << 4);
    write_be16(prx.data() + 0x240 + 6, 1u);
    write_be64(prx.data() + 0x240 + 8, 0x0u);
    // sym[1]: module_stop (STB_GLOBAL=1, shndx=1, value=0x10)
    write_be32(prx.data() + 0x240 + 24 + 0, 14u);
    prx[0x240 + 24 + 4] = (1u << 4);
    write_be16(prx.data() + 0x240 + 24 + 6, 1u);
    write_be64(prx.data() + 0x240 + 24 + 8, 0x10u);

    auto prx_res = prx_loader.LoadModule(mem, mem_sz, 0x120000u, prx.data(), prx.size(), "int_test.prx");
    CHECK(prx_res.success, "P13 PRX load succeeded");
    uint32_t start_addr = 0, stop_addr = 0;
    CHECK(prx_loader.ResolveExport(prx_res.handle, "module_start", start_addr) && start_addr == 0x120000u,
          "P13 PRX export module_start resolved to 0x120000");
    CHECK(prx_loader.ResolveExport(prx_res.handle, "module_stop", stop_addr) && stop_addr == 0x120010u,
          "P13 PRX export module_stop resolved to 0x120010");
    CHECK(prx_loader.GetModule(prx_res.handle)->state == PrxModuleState::Loaded,
          "P13 PRX initial state == Loaded");
    CHECK(prx_loader.InitializeModule(prx_res.handle) &&
          prx_loader.GetModule(prx_res.handle)->state == PrxModuleState::Initialized,
          "P13 PRX transition Loaded -> Initialized");
    CHECK(!prx_loader.InitializeModule(prx_res.handle), "P13 double InitializeModule rejected");

    // 3. HLE NID resolution & invocation
    hle.RegisterFunction("cellTest", 0x12345678u, "add_pair",
                         [](uint64_t a, uint64_t b, uint64_t, uint64_t) -> int64_t { return static_cast<int64_t>(a + b); });
    bool resolved = false;
    CHECK(hle.Invoke("cellTest", 0x12345678u, 19, 23, 0, 0, resolved) == 42 && resolved,
          "P13 HLE NID invoke returned 42");

    // 4. SPU Mailbox + Signal Channels + List DMA (GETL/PUTL)
    PpuState s;
    s.gpr[3] = 0x3000; s.gpr[4] = 1; s.gpr[5] = 100;
    CHECK(lv2.HandleSyscall(s, mem, mem_sz, 170) == 0, "P13 SPU group created");
    const uint32_t gid = read_be32(mem + 0x3000);
    s.gpr[3] = 0x3004; s.gpr[4] = gid; s.gpr[5] = 0; s.gpr[6] = 0; s.gpr[7] = 0; s.gpr[8] = 0;
    CHECK(lv2.HandleSyscall(s, mem, mem_sz, 172) == 0, "P13 SPU thread initialized");
    const uint32_t spu_tid = read_be32(mem + 0x3004);
    SpuInterpreter* spu = lv2.GetSpuInterpreter(spu_tid);
    CHECK(spu != nullptr, "P13 got SpuInterpreter pointer");

    // Mailbox FIFO depth=4 & full check
    CHECK(spu->PushInMbox(100u) && spu->PushInMbox(200u) && spu->PushInMbox(300u) && spu->PushInMbox(400u),
          "P13 pushed 4 values to SPU inbound mailbox");
    CHECK(!spu->PushInMbox(500u), "P13 inbound mailbox rejects 5th entry (full)");
    spu->WriteSignal1(0xA5A5u);

    // Encode SPU program:
    //   RDCH r4, SPU_RdInMbox (29)   -> reads 100
    //   AI   r4, r4, 5               -> 105
    //   WRCH SPU_WrOutMbox (28), r4  -> sends 105 to PPU
    //   RDCH r5, SPU_RdSigNotify1(3) -> reads 0xA5A5
    //   STQD r5, 0x100(r0)           -> stores 0xA5A5 to LS 0x100
    //   STOP 0x33
    auto spu_rdch = [](uint32_t rt, uint32_t ch) -> uint32_t {
        return (0x00Du << 21) | ((ch & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    auto spu_wrch = [](uint32_t ch, uint32_t rt) -> uint32_t {
        return (0x10Du << 21) | ((ch & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    auto spu_ai = [](uint32_t rt, uint32_t ra, int32_t i10) -> uint32_t {
        return (0x1Cu << 24) | ((static_cast<uint32_t>(i10) & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    auto spu_stqd = [](uint32_t rt, uint32_t ra, int32_t byte_off) -> uint32_t {
        return (0x24u << 24) | ((static_cast<uint32_t>(byte_off >> 4) & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    spu->WriteLsBe32(0x00, spu_rdch(4, SPU_RdInMbox));
    spu->WriteLsBe32(0x04, spu_ai(4, 4, 5));
    spu->WriteLsBe32(0x08, spu_wrch(SPU_WrOutMbox, 4));
    spu->WriteLsBe32(0x0C, spu_rdch(5, SPU_RdSigNotify1));
    spu->WriteLsBe32(0x10, spu_stqd(5, 0, 0x100));
    spu->WriteLsBe32(0x14, 0x33u); // STOP 0x33

    s.gpr[3] = gid;
    CHECK(lv2.HandleSyscall(s, mem, mem_sz, 173) == 0, "P13 SPU group start");
    s.gpr[3] = gid; s.gpr[4] = 0x3010; s.gpr[5] = 0x3014;
    CHECK(lv2.HandleSyscall(s, mem, mem_sz, 178) == 0, "P13 SPU group join");
    uint32_t out_mb = 0, ls_sig = 0;
    CHECK(spu->PopOutMbox(out_mb) && out_mb == 105u, "P13 SPU outbound mailbox received 105");
    spu->ReadLsBe32(0x100, ls_sig);
    CHECK(ls_sig == 0xA5A5u, "P13 SPU signal notify1 delivered 0xA5A5");

    // 5. List DMA (MFC_GETL_CMD scatter/gather 2 entries + MFC_PUTL_CMD + invalid entry rejection)
    write_be32(mem + 0x4000, 0x11112222u);
    write_be32(mem + 0x4100, 0x33334444u);
    // DMA List at LS 0x800: entry0={size=16, ea=0x4000}, entry1={size=16, ea=0x4100}
    spu->WriteLsBe32(0x800, 16u); spu->WriteLsBe32(0x804, 0x4000u);
    spu->WriteLsBe32(0x808, 16u); spu->WriteLsBe32(0x80C, 0x4100u);
    MfcCommand getl{0x400u, 0x800u, 0u, 16u, 2u, MFC_GETL_CMD};
    CHECK(spu->ExecuteMfcDma(getl), "P13 MFC_GETL_CMD succeeded");
    uint32_t g0 = 0, g1 = 0;
    spu->ReadLsBe32(0x400u, g0); spu->ReadLsBe32(0x410u, g1);
    CHECK(g0 == 0x11112222u && g1 == 0x33334444u, "P13 MFC_GETL gathered both entries accurately");
    CHECK(spu->State().dma_list_entries == 2, "P13 dma_list_entries == 2");

    // PUTL back to 0x4200 / 0x4300
    spu->WriteLsBe32(0x810, 16u); spu->WriteLsBe32(0x814, 0x4200u);
    spu->WriteLsBe32(0x818, 16u); spu->WriteLsBe32(0x81C, 0x4300u);
    MfcCommand putl{0x400u, 0x810u, 0u, 16u, 3u, MFC_PUTL_CMD};
    CHECK(spu->ExecuteMfcDma(putl) && read_be32(mem + 0x4200) == 0x11112222u && read_be32(mem + 0x4300) == 0x33334444u,
          "P13 MFC_PUTL scattered both entries to main memory");

    // Invalid zero-size list entry rejected
    spu->WriteLsBe32(0x820, 0u); spu->WriteLsBe32(0x824, 0x4000u);
    MfcCommand bad_list{0x400u, 0x820u, 0u, 8u, 4u, MFC_GETL_CMD};
    CHECK(!spu->ExecuteMfcDma(bad_list), "P13 MFC_GETL rejects zero-size list entry");

    // 6. RSX command submission & Audio PCM generation
    rsx.Commands().ProcessMethod(0x1D90u, 0xFF00FF00u);
    rsx.Commands().ProcessMethod(0x1814u, (2u << 24) | 0u);
    CHECK(rsx.RecordedDraws().size() == 1 && rsx.Commands().DrawsIssued() == 1, "P13 RSX draw recorded");
    CHECK(audio.PushTestTone(440.0f, 128, 0.25f) == 128, "P13 Audio 440Hz PCM pushed");
    float pcm[256] = {};
    CHECK(audio.PullFrames(pcm, 128) == 128, "P13 Audio 128 stereo frames pulled");

    // 7. Module Finalize, Unload & Full Reset
    CHECK(prx_loader.FinalizeModule(prx_res.handle) &&
          prx_loader.GetModule(prx_res.handle)->state == PrxModuleState::Finalized,
          "P13 PRX transition Initialized -> Finalized");
    CHECK(prx_loader.UnloadModule(prx_res.handle, mem, mem_sz) && prx_loader.LoadedModuleCount() == 0,
          "P13 PRX unloaded cleanly");
    s.gpr[3] = gid;
    CHECK(lv2.HandleSyscall(s, mem, mem_sz, 171) == 0 && lv2.ActiveSpuWorkerCount() == 0,
          "P13 SPU group destroyed with zero leaked workers");
}

static void test_phase14_prx_guest_exec_and_spu_atomics() {
    // 1. Real PRX module_start / module_stop guest PowerPC64 execution + rollback
    PpuInterpreter ppu(2u * 1024u * 1024u);
    uint8_t* mem = ppu.MemoryData();
    const uint32_t mem_sz = ppu.MemorySize();
    PrxLoader loader;

    auto ppc_addi = [](uint32_t rt, uint32_t ra, int16_t imm) -> uint32_t {
        return (14u << 26) | (rt << 21) | (ra << 16) | (static_cast<uint16_t>(imm));
    };
    auto ppc_stw = [](uint32_t rs, uint32_t ra, int16_t d) -> uint32_t {
        return (36u << 26) | (rs << 21) | (ra << 16) | (static_cast<uint16_t>(d));
    };
    constexpr uint32_t PPC_BLR = 0x4E800020u;

    std::vector<uint8_t> prx(0x300, 0);
    prx[0] = 0x7F; prx[1] = 'E'; prx[2] = 'L'; prx[3] = 'F';
    prx[4] = 2; prx[5] = 2; prx[6] = 1;
    write_be16(prx.data() + 16, 0xFFA4u); // ET_SCE_PPURELOCATABLEEXEC
    write_be16(prx.data() + 18, 21u);     // EM_PPC64
    write_be32(prx.data() + 20, 1u);
    write_be64(prx.data() + 32, 64u);
    write_be64(prx.data() + 40, 128u);
    write_be16(prx.data() + 54, 56u);
    write_be16(prx.data() + 56, 1u);
    write_be16(prx.data() + 58, 64u);
    write_be16(prx.data() + 60, 3u);

    // PT_LOAD vaddr=0, offset=0x200, size=0x40
    write_be32(prx.data() + 64 + 0, 1u);
    write_be64(prx.data() + 64 + 8, 0x200u);
    write_be64(prx.data() + 64 + 32, 0x40u);
    write_be64(prx.data() + 64 + 40, 0x40u);

    // module_start at +0x00: STW r4, 0x30(r0); ADDI r3, r0, 0; BLR
    write_be32(prx.data() + 0x200 + 0, ppc_stw(4, 0, 0x30));
    write_be32(prx.data() + 0x200 + 4, ppc_addi(3, 0, 0));
    write_be32(prx.data() + 0x200 + 8, PPC_BLR);
    // module_stop at +0x10: ADDI r4, r0, 0x77; STW r4, 0x34(r0); ADDI r3, r0, 0; BLR
    write_be32(prx.data() + 0x200 + 16, ppc_addi(4, 0, 0x77));
    write_be32(prx.data() + 0x200 + 20, ppc_stw(4, 0, 0x34));
    write_be32(prx.data() + 0x200 + 24, ppc_addi(3, 0, 0));
    write_be32(prx.data() + 0x200 + 28, PPC_BLR);

    // .symtab (2 syms) + .strtab
    write_be32(prx.data() + 128 + 64 + 4, 2u);
    write_be64(prx.data() + 128 + 64 + 24, 0x240u);
    write_be64(prx.data() + 128 + 64 + 32, 48u);
    write_be32(prx.data() + 128 + 64 + 40, 2u);
    write_be32(prx.data() + 128 + 128 + 4, 3u);
    write_be64(prx.data() + 128 + 128 + 24, 0x280u);
    write_be64(prx.data() + 128 + 128 + 32, 32u);
    std::memcpy(prx.data() + 0x281, "module_start", 12);
    std::memcpy(prx.data() + 0x28E, "module_stop", 11);
    write_be32(prx.data() + 0x240 + 0, 1u);
    prx[0x240 + 4] = (1u << 4);
    write_be16(prx.data() + 0x240 + 6, 1u);
    write_be64(prx.data() + 0x240 + 8, 0x0u);
    write_be32(prx.data() + 0x240 + 24 + 0, 14u);
    prx[0x240 + 24 + 4] = (1u << 4);
    write_be16(prx.data() + 0x240 + 24 + 6, 1u);
    write_be64(prx.data() + 0x240 + 24 + 8, 0x10u);

    auto load = loader.LoadModule(mem, mem_sz, 0x140000u, prx.data(), prx.size(), "guest_init.prx");
    CHECK(load.success, "P14 PRX loaded");
    uint64_t ret = 99;
    std::string err;
    // Out-of-bounds entry jump refused
    CHECK(!loader.ExecuteModuleEntry(ppu, load.handle, 0x1000u, 0, 0, ret, err),
          "P14 ExecuteModuleEntry rejects jump outside mapped module");
    // Real guest module_start execution
    CHECK(loader.StartModule(ppu, load.handle, 0, 0x4242u, ret, err) && ret == 0,
          "P14 StartModule executed guest module_start and returned 0");
    CHECK(read_be32(mem + 0x30) == 0x4242u, "P14 module_start modified guest memory[0x30] == 0x4242");
    CHECK(loader.GetModule(load.handle)->state == PrxModuleState::Initialized,
          "P14 module transitioned Loaded -> Initialized");
    // Real guest module_stop execution
    CHECK(loader.StopModule(ppu, load.handle, 0, 0, ret, err) && ret == 0,
          "P14 StopModule executed guest module_stop and returned 0");
    CHECK(read_be32(mem + 0x34) == 0x77u, "P14 module_stop modified guest memory[0x34] == 0x77");
    CHECK(loader.UnloadModule(load.handle, mem, mem_sz), "P14 UnloadModule cleaned up");

    // Failing module_start rollback test (returns 1 instead of 0)
    write_be32(prx.data() + 0x200 + 4, ppc_addi(3, 0, 1));
    auto fail_load = loader.LoadModule(mem, mem_sz, 0x140000u, prx.data(), prx.size(), "fail_init.prx");
    CHECK(fail_load.success && !loader.StartModule(ppu, fail_load.handle, 0, 0, ret, err) && ret == 1,
          "P14 failing module_start rejected with ret=1");
    CHECK(loader.GetModule(fail_load.handle)->state == PrxModuleState::Loaded,
          "P14 failing module_start rolled back state to Loaded");
    loader.UnloadModule(fail_load.handle, mem, mem_sz);

    // 2. Real SPU Atomic MFC_GETLLAR / MFC_PUTLLC / MFC_PUTLLUC contention across 2 SPUs
    SpuInterpreter spu_a, spu_b;
    spu_a.AttachMainMemory(mem, mem_sz);
    spu_b.AttachMainMemory(mem, mem_sz);
    const uint32_t line_ea = 0x5000u; // 128B aligned
    write_be32(mem + line_ea, 0xAAAAAAAAu);

    MfcCommand get_a{0x1000u, line_ea, 0, 128u, 0, MFC_GETLLAR_CMD};
    MfcCommand get_b{0x1000u, line_ea, 0, 128u, 0, MFC_GETLLAR_CMD};
    CHECK(spu_a.ExecuteMfcDma(get_a) && spu_a.State().mfc_atomic_status == MFC_GETLLAR_SUCCESS,
          "P14 SPU A MFC_GETLLAR succeeded");
    CHECK(spu_b.ExecuteMfcDma(get_b) && spu_b.State().mfc_atomic_status == MFC_GETLLAR_SUCCESS,
          "P14 SPU B MFC_GETLLAR succeeded");

    // SPU B modifies its LS copy and commits first -> succeeds & invalidates SPU A's reservation
    spu_b.WriteLsBe32(0x1000u, 0xBBBBBBBBu);
    MfcCommand put_b{0x1000u, line_ea, 0, 128u, 0, MFC_PUTLLC_CMD};
    CHECK(spu_b.ExecuteMfcDma(put_b) && spu_b.State().mfc_atomic_status == MFC_PUTLLC_SUCCESS,
          "P14 SPU B MFC_PUTLLC won race (SUCCESS=0)");
    CHECK(read_be32(mem + line_ea) == 0xBBBBBBBBu, "P14 main memory updated by SPU B");

    // SPU A tries to commit stale reservation -> MUST FAIL & preserve SPU B's value
    spu_a.WriteLsBe32(0x1000u, 0xCCCCCCCCu);
    MfcCommand put_a{0x1000u, line_ea, 0, 128u, 0, MFC_PUTLLC_CMD};
    CHECK(spu_a.ExecuteMfcDma(put_a) && spu_a.State().mfc_atomic_status == MFC_PUTLLC_FAILURE,
          "P14 SPU A MFC_PUTLLC lost reservation (FAILURE=1)");
    CHECK(read_be32(mem + line_ea) == 0xBBBBBBBBu, "P14 failed PUTLLC did not clobber memory");
    CHECK(spu_a.State().atomic_failures == 1, "P14 SPU A atomic_failures == 1");

    // PUTLLUC unconditional store succeeds & writes
    spu_a.WriteLsBe32(0x1000u, 0xDDDDDDDDu);
    MfcCommand putluc{0x1000u, line_ea, 0, 128u, 0, MFC_PUTLLUC_CMD};
    CHECK(spu_a.ExecuteMfcDma(putluc) && spu_a.State().mfc_atomic_status == MFC_PUTLLUC_SUCCESS &&
          read_be32(mem + line_ea) == 0xDDDDDDDDu, "P14 MFC_PUTLLUC succeeded unconditionally");

    // Unaligned GETLLAR rejected
    MfcCommand bad_get{0x1000u, line_ea + 4u, 0, 128u, 0, MFC_GETLLAR_CMD};
    CHECK(!spu_a.ExecuteMfcDma(bad_get), "P14 unaligned MFC_GETLLAR rejected with DmaFault");

    // 3. 5 new upstream-verified SPU opcodes: SFH, AH, FSM, SUMB, MPYHH + boundary checks
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return ((op11 & 0x7FFu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    SpuInterpreter s;
    s.State().gpr[1].u16[0] = 0xFFFFu; s.State().gpr[2].u16[0] = 0x0002u; // wraparound test
    s.State().gpr[3].u32[0] = 0x0005u; // FSM bits 0 and 2
    s.State().gpr[4].u8[0] = 1; s.State().gpr[4].u8[1] = 2; s.State().gpr[4].u8[2] = 3; s.State().gpr[4].u8[3] = 4; // sum=10
    s.State().gpr[5].u8[0] = 10; s.State().gpr[5].u8[1] = 20; s.State().gpr[5].u8[2] = 30; s.State().gpr[5].u8[3] = 40; // sum=100
    s.State().gpr[6].u32[0] = 0xFFFE0000u; // -2 in high halfword
    s.State().gpr[7].u32[0] = 0xFFFD0000u; // -3 in high halfword

    s.WriteLsBe32(0x00, spu_rr(0x0C8u, 2, 1, 10)); // AH r10, r1, r2 -> 0xFFFF + 2 = 1
    s.WriteLsBe32(0x04, spu_rr(0x048u, 1, 2, 11)); // SFH r11, r2, r1 -> 0xFFFF - 2 = 0xFFFD
    s.WriteLsBe32(0x08, spu_rr(0x1B4u, 0, 3, 12)); // FSM r12, r3 -> [all, 0, all, 0]
    s.WriteLsBe32(0x0C, spu_rr(0x253u, 5, 4, 13)); // SUMB r13, r4, r5 -> u16[0]=100, u16[1]=10
    s.WriteLsBe32(0x10, spu_rr(0x3C6u, 7, 6, 14)); // MPYHH r14, r6, r7 -> (-2)*(-3) = 6
    s.WriteLsBe32(0x14, 0x44u); // STOP 0x44
    s.Run(32);

    CHECK(s.State().gpr[10].u16[0] == 1u, "P14 SPU AH 16-bit wraparound 0xFFFF+2==1");
    CHECK(s.State().gpr[11].u16[0] == 0xFFFDu, "P14 SPU SFH 0xFFFF-2==0xFFFD");
    CHECK(s.State().gpr[12].u32[0] == 0xFFFFFFFFu && s.State().gpr[12].u32[1] == 0u &&
          s.State().gpr[12].u32[2] == 0xFFFFFFFFu && s.State().gpr[12].u32[3] == 0u, "P14 SPU FSM mask");
    CHECK(s.State().gpr[13].u16[0] == 100u && s.State().gpr[13].u16[1] == 10u, "P14 SPU SUMB byte sums");
    CHECK(s.State().gpr[14].s32[0] == 6, "P14 SPU MPYHH (-2)*(-3)==6");
}

static void test_phase15_opcode_parity_and_fpu_boundaries() {
    // 1. PPU MULHDU (xo=9), POPCNTB (xo=122), CMPB (xo=508)
    PpuInterpreter ppu(64u * 1024u);
    auto ppc_xo10 = [](uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo) -> uint32_t {
        return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1);
    };
    auto ppc_fop = [](uint32_t op, uint32_t frt, uint32_t fra, uint32_t frb, uint32_t frc, uint32_t xo) -> uint32_t {
        return (op << 26) | (frt << 21) | (fra << 16) | (frb << 11) | (frc << 6) | (xo << 1);
    };
    ppu.State().gpr[1] = 0xFFFFFFFFFFFFFFFFULL;
    ppu.State().gpr[2] = 0xFFFFFFFFFFFFFFFFULL;
    ppu.State().gpr[3] = 0xFF00AA5501800F7FULL;
    ppu.State().gpr[4] = 0x1122334455667788ULL;
    ppu.State().gpr[5] = 0x11FF33EE55CC77AAULL;

    ppu.WriteBe32(0x00, ppc_xo10(10, 1, 2, 9));   // MULHDU r10, r1, r2 -> 0xFFFFFFFFFFFFFFFE
    ppu.WriteBe32(0x04, ppc_xo10(3, 11, 0, 122)); // POPCNTB r11, r3
    ppu.WriteBe32(0x08, ppc_xo10(4, 12, 5, 508)); // CMPB r12, r4, r5 -> 0xFF00FF00FF00FF00
    ppu.WriteBe32(0x0C, ppc_fop(63, 3, 1, 2, 0, 21)); // FADD f3, f1, f2 (+Inf + -Inf = NaN)
    ppu.WriteBe32(0x10, ppc_fop(63, 4, 0, 1, 0, 264)); // FABS f4, f1
    ppu.WriteBe32(0x14, ppc_fop(63, 5, 0, 6, 0, 40));  // FNEG f5, f6 (-0.0 -> +0.0)
    ppu.WriteBe32(0x18, 0x44000002u); // SC (halts via no handler? use loop step)

    ppu.State().fpr[1] = std::numeric_limits<double>::infinity();
    ppu.State().fpr[2] = -std::numeric_limits<double>::infinity();
    ppu.State().fpr[6] = -0.0;

    for (int i = 0; i < 6; ++i) ppu.Step();
    CHECK(ppu.State().gpr[10] == 0xFFFFFFFFFFFFFFFEULL, "P15 PPU MULHDU max*max high 64");
    CHECK(ppu.State().gpr[11] == 0x0800040401010407ULL, "P15 PPU POPCNTB per-byte counts");
    CHECK(ppu.State().gpr[12] == 0xFF00FF00FF00FF00ULL, "P15 PPU CMPB alternating byte matches");
    CHECK(std::isnan(ppu.State().fpr[3]), "P15 PPU FADD (+Inf + -Inf) == NaN");
    CHECK(std::isinf(ppu.State().fpr[4]) && ppu.State().fpr[4] > 0, "P15 PPU FABS(+Inf) == +Inf");
    CHECK(ppu.State().fpr[5] == 0.0 && !std::signbit(ppu.State().fpr[5]), "P15 PPU FNEG(-0.0) == +0.0");

    // 2. SPU FSMH (0x1B5), FSMB (0x1B6), ROTQMBY (0x1DD), ROTQMBII (0x1F9), SHLQBII (0x1FB)
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return ((op11 & 0x7FFu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    SpuInterpreter s;
    s.State().gpr[1].u32[0] = 0x00A5u; // bits 0,2,5,7
    s.State().gpr[2].u8[0] = 0x01; s.State().gpr[2].u8[1] = 0x02; s.State().gpr[2].u8[2] = 0x03; s.State().gpr[2].u8[3] = 0x04;
    s.State().gpr[3].u32[0] = static_cast<uint32_t>(-1); // ROTQMBY shift right by 1 byte
    s.State().gpr[4].f32[0] = std::numeric_limits<float>::infinity();
    s.State().gpr[5].f32[0] = -std::numeric_limits<float>::infinity();
    s.State().gpr[6].u8[0] = 0x81; s.State().gpr[6].u8[1] = 0x42;

    s.WriteLsBe32(0x00, spu_rr(0x1B5u, 0, 1, 10)); // FSMH r10, r1
    s.WriteLsBe32(0x04, spu_rr(0x1B6u, 0, 1, 11)); // FSMB r11, r1
    s.WriteLsBe32(0x08, spu_rr(0x1DDu, 3, 2, 12)); // ROTQMBY r12, r2, r3
    s.WriteLsBe32(0x0C, spu_rr(0x1FBu, 1, 6, 13)); // SHLQBII r13, r6, 1
    s.WriteLsBe32(0x10, spu_rr(0x1F9u, 7, 6, 14)); // ROTQMBII r14, r6, 7 (shift right by 1 bit)
    s.WriteLsBe32(0x14, spu_rr(0x2C4u, 5, 4, 15)); // FA r15, r4, r5 (+Inf + -Inf = NaN)
    s.WriteLsBe32(0x18, 0x55u); // STOP 0x55
    s.Run(32);

    CHECK(s.State().gpr[10].u16[0] == 0xFFFFu && s.State().gpr[10].u16[1] == 0u &&
          s.State().gpr[10].u16[2] == 0xFFFFu && s.State().gpr[10].u16[7] == 0xFFFFu, "P15 SPU FSMH mask");
    CHECK(s.State().gpr[11].u8[0] == 0xFFu && s.State().gpr[11].u8[1] == 0u &&
          s.State().gpr[11].u8[5] == 0xFFu && s.State().gpr[11].u8[7] == 0xFFu, "P15 SPU FSMB mask");
    CHECK(s.State().gpr[12].u8[0] == 0x02 && s.State().gpr[12].u8[1] == 0x03 &&
          s.State().gpr[12].u8[2] == 0x04 && s.State().gpr[12].u8[15] == 0x00, "P15 SPU ROTQMBY shift right 1 byte");
    CHECK(s.State().gpr[13].u8[0] == 0x02 && s.State().gpr[13].u8[1] == 0x85, "P15 SPU SHLQBII shift left 1 bit w/ carry");
    CHECK(s.State().gpr[14].u8[0] == 0x40 && s.State().gpr[14].u8[1] == 0x21, "P15 SPU ROTQMBII shift right 1 bit w/ carry");
    CHECK(std::isnan(s.State().gpr[15].f32[0]), "P15 SPU FA (+Inf + -Inf) == NaN");
}

static void test_phase16_lmw_stmw_and_spu_carry() {
    // 1. PPU STMW (op=47) / LMW (op=46)
    PpuInterpreter ppu(64u * 1024u);
    auto ppc_d = [](uint32_t op, uint32_t rt, uint32_t ra, int16_t d) -> uint32_t {
        return (op << 26) | (rt << 21) | (ra << 16) | static_cast<uint16_t>(d);
    };
    ppu.State().gpr[28] = 0x11111111u;
    ppu.State().gpr[29] = 0x22222222u;
    ppu.State().gpr[30] = 0x33333333u;
    ppu.State().gpr[31] = 0x44444444u;
    ppu.WriteBe32(0x00, ppc_d(47, 28, 0, 0x200)); // STMW r28, 0x200(r0)
    ppu.WriteBe32(0x04, ppc_d(46, 28, 0, 0x200)); // LMW  r28, 0x200(r0)
    ppu.Step();
    ppu.State().gpr[28] = ppu.State().gpr[29] = ppu.State().gpr[30] = ppu.State().gpr[31] = 0;
    ppu.Step();
    CHECK(ppu.State().gpr[28] == 0x11111111u && ppu.State().gpr[29] == 0x22222222u &&
          ppu.State().gpr[30] == 0x33333333u && ppu.State().gpr[31] == 0x44444444u,
          "P16 PPU STMW/LMW round-trip r28..r31");

    // 2. SPU CG (0x0C2), ADDX (0x340), BG (0x042), SFX (0x341)
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return ((op11 & 0x7FFu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    SpuInterpreter s;
    s.State().gpr[1].u32[0] = 0xFFFFFFFFu;
    s.State().gpr[2].u32[0] = 0x00000002u;
    s.State().gpr[3].u32[0] = 0x00000010u; // high word a
    s.State().gpr[4].u32[0] = 0x00000020u; // high word b
    s.State().gpr[5].u32[0] = 5u;
    s.State().gpr[6].u32[0] = 3u;

    s.WriteLsBe32(0x00, spu_rr(0x0C2u, 2, 1, 10)); // CG   r10, r1, r2 -> carry = 1
    s.WriteLsBe32(0x04, spu_rr(0x340u, 4, 3, 10)); // ADDX r10, r3, r4 -> 0x10 + 0x20 + 1 = 0x31
    s.WriteLsBe32(0x08, spu_rr(0x042u, 5, 6, 11)); // BG   r11, r6, r5 -> (5 >= 3) = 1
    s.WriteLsBe32(0x0C, spu_rr(0x341u, 5, 6, 11)); // SFX  r11, r6, r5 -> 5 + ~3 + 1 = 2
    s.WriteLsBe32(0x10, 0x66u); // STOP 0x66
    s.Run(16);

    CHECK(s.State().gpr[10].u32[0] == 0x31u, "P16 SPU CG+ADDX carry propagation");
    CHECK(s.State().gpr[11].u32[0] == 2u, "P16 SPU BG+SFX borrow propagation");
}

static void test_phase17_div_overflow_and_spu_qshift() {
    auto ppc_xo = [](uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo) -> uint32_t {
        return (31u << 26) | ((rt & 31u) << 21) | ((ra & 31u) << 16) | ((rb & 31u) << 11) | ((xo & 1023u) << 1);
    };
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return ((op11 & 0x7FFu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };

    // 1. PPU DIVWO / DIVDO overflow & sticky XER[SO]
    {
        PpuInterpreter ppu(64u * 1024u);
        auto& s = ppu.State();

        uint32_t pc = 0x00;
        const uint32_t prog[] = {
            ppc_xo(3, 1, 2, 491u | 512u), // DIVWO r3, r1, r2 (INT32_MIN / -1 -> OV|SO)
            ppc_xo(4, 5, 6, 491u | 512u), // DIVWO r4, r5, r6 (20 / 4 -> clears OV, keeps SO sticky)
            ppc_xo(7, 8, 9, 489u | 512u), // DIVDO r7, r8, r9 (INT64_MIN / -1 -> OV|SO)
            ppc_xo(10, 5, 11, 459u | 512u), // DIVWUO r10, r5, r11 (div by 0 -> OV|SO)
        };
        for (uint32_t insn : prog) {
            ppu.WriteBe32(pc, insn);
            pc += 4;
        }
        s.gpr[1] = static_cast<uint64_t>(static_cast<int64_t>(INT32_MIN));
        s.gpr[2] = static_cast<uint64_t>(static_cast<int64_t>(-1));
        s.gpr[5] = 20;
        s.gpr[6] = 4;
        s.gpr[8] = static_cast<uint64_t>(INT64_MIN);
        s.gpr[9] = static_cast<uint64_t>(-1);
        s.gpr[11] = 0;

        CHECK(ppu.Step(), "P17 PPU DIVWO INT32_MIN/-1 executes");
        CHECK((s.xer & 0xC0000000u) == 0xC0000000u, "P17 PPU DIVWO sets XER[OV] and XER[SO]");
        CHECK(ppu.Step(), "P17 PPU DIVWO normal div executes");
        CHECK(s.gpr[4] == 5 && (s.xer & 0xC0000000u) == 0x80000000u, "P17 PPU DIVWO clears OV while keeping SO sticky");
        s.xer = 0;
        CHECK(ppu.Step(), "P17 PPU DIVDO INT64_MIN/-1 executes");
        CHECK((s.xer & 0xC0000000u) == 0xC0000000u, "P17 PPU DIVDO sets XER[OV] and XER[SO]");
        s.xer = 0;
        CHECK(ppu.Step(), "P17 PPU DIVWUO div-by-zero executes");
        CHECK((s.xer & 0xC0000000u) == 0xC0000000u, "P17 PPU DIVWUO div-by-zero sets XER[OV] and XER[SO]");
    }

    // 2. SPU quadword bit/byte shifts & rotates (ROTQBYBI, ROTQMBYBI, SHLQBYBI, ROTQBI, SHLQBI, ROTQBII)
    {
        SpuInterpreter spu;
        auto& s = spu.State();
        V128 src{};
        for (int i = 0; i < 16; ++i) src.u8[i] = static_cast<uint8_t>(0x10 + i);
        s.gpr[1] = src;
        s.gpr[2].u32[0] = 2u << 3; // 2 bytes in bit-shift field
        s.gpr[3].u32[0] = 3u;      // 3 bits

        const uint32_t prog[] = {
            spu_rr(0x1CCu, 2, 1, 10), // ROTQBYBI r10, r1, r2 (rotate left by 2 bytes)
            spu_rr(0x1CDu, 2, 1, 11), // ROTQMBYBI r11, r1, r2 (0-2 = 30 -> 0s)
            spu_rr(0x1CFu, 2, 1, 12), // SHLQBYBI r12, r1, r2 (shift left by 2 bytes)
            spu_rr(0x1D8u, 3, 1, 13), // ROTQBI r13, r1, r3 (rotate left by 3 bits)
            spu_rr(0x1DBu, 3, 1, 14), // SHLQBI r14, r1, r3 (shift left by 3 bits)
            spu_rr(0x1F8u, 3, 1, 15), // ROTQBII r15, r1, 3
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) {
            spu.WriteLsBe32(pc, insn);
            pc += 4;
        }
        for (int i = 0; i < 6; ++i) CHECK(spu.Step(), "P17 SPU qshift step succeeds");

        CHECK(s.gpr[10].u8[0] == 0x1E && s.gpr[10].u8[2] == 0x10, "P17 SPU ROTQBYBI rotates 2 bytes");
        CHECK(s.gpr[11].u8[0] == 0x00 && s.gpr[11].u8[15] == 0x00, "P17 SPU ROTQMBYBI (30-byte shift) zeros quadword");
        CHECK(s.gpr[12].u8[0] == 0x00 && s.gpr[12].u8[2] == 0x10, "P17 SPU SHLQBYBI shifts left 2 bytes with zero fill");
        CHECK(s.gpr[13].u8[0] == static_cast<uint8_t>((0x10u << 3) | (0x1Fu >> 5)), "P17 SPU ROTQBI wraps MSB into byte 0");
        CHECK(s.gpr[14].u8[0] == static_cast<uint8_t>(0x10u << 3) &&
              s.gpr[14].u8[1] == static_cast<uint8_t>((0x11u << 3) | (0x10u >> 5)),
              "P17 SPU SHLQBI shifts left 3 bits across bytes");
        CHECK(s.gpr[15].u8[0] == s.gpr[13].u8[0] && s.gpr[15].u8[15] == s.gpr[13].u8[15],
              "P17 SPU ROTQBII matches ROTQBI");
    }
}

static void test_phase18_ppu_oe_overflow() {
    auto ppc_xo = [](uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo) -> uint32_t {
        return (31u << 26) | ((rt & 31u) << 21) | ((ra & 31u) << 16) | ((rb & 31u) << 11) | ((xo & 1023u) << 1);
    };
    PpuInterpreter ppu(64u * 1024u);
    auto& s = ppu.State();

    uint32_t pc = 0x00;
    const uint32_t prog[] = {
        ppc_xo(3, 1, 2, 266u | 512u), // ADDO   r3, r1, r2 (INT64_MAX + 1 -> OV|SO)
        ppc_xo(4, 5, 6, 266u | 512u), // ADDO   r4, r5, r6 (10 + 20 -> clears OV, keeps SO)
        ppc_xo(7, 1, 8, 40u  | 512u), // SUBFO  r7, r1, r8 (INT64_MIN - INT64_MAX -> OV|SO)
        ppc_xo(9, 8, 0, 104u | 512u), // NEGO   r9, r8 (-INT64_MIN -> OV|SO)
        ppc_xo(10, 11, 11, 235u | 512u), // MULLWO r10, r11, r11 (0x10000 * 0x10000 -> OV|SO)
        ppc_xo(12, 1, 13, 233u | 512u),  // MULLDO r12, r1, r13 (INT64_MAX * 2 -> OV|SO)
        ppc_xo(14, 1, 2, 10u | 512u),    // ADDCO  r14, r1, r2 (INT64_MAX + 1 -> OV|SO, CA=0)
        ppc_xo(15, 1, 8, 8u  | 512u),    // SUBFCO r15, r1, r8 (INT64_MIN - INT64_MAX -> OV|SO, CA=1)
    };
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }

    s.gpr[1] = static_cast<uint64_t>(INT64_MAX);
    s.gpr[2] = 1ULL;
    s.gpr[5] = 10ULL;
    s.gpr[6] = 20ULL;
    s.gpr[8] = static_cast<uint64_t>(INT64_MIN);
    s.gpr[11] = 0x10000ULL;
    s.gpr[13] = 2ULL;

    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xC0000000u) == 0xC0000000u, "P18 PPU ADDO overflow sets OV|SO");
    CHECK(ppu.Step() && s.gpr[4] == 30ULL && (s.xer & 0xC0000000u) == 0x80000000u, "P18 PPU ADDO clears OV, keeps SO sticky");
    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xC0000000u) == 0xC0000000u, "P18 PPU SUBFO overflow sets OV|SO");
    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xC0000000u) == 0xC0000000u, "P18 PPU NEGO INT64_MIN sets OV|SO");
    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xC0000000u) == 0xC0000000u, "P18 PPU MULLWO overflow sets OV|SO");
    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xC0000000u) == 0xC0000000u, "P18 PPU MULLDO overflow sets OV|SO");
    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xE0000000u) == 0xC0000000u, "P18 PPU ADDCO overflow sets OV|SO, leaves CA=0");
    s.xer = 0; CHECK(ppu.Step() && (s.xer & 0xE0000000u) == 0xE0000000u, "P18 PPU SUBFCO overflow sets OV|SO|CA");
}

static void test_phase19_traps_and_string_ls() {
    auto ppc_xo = [](uint32_t to_or_rt, uint32_t ra, uint32_t rb, uint32_t xo) -> uint32_t {
        return (31u << 26) | ((to_or_rt & 31u) << 21) | ((ra & 31u) << 16) | ((rb & 31u) << 11) | ((xo & 1023u) << 1);
    };
    auto ppc_d = [](uint32_t op, uint32_t to, uint32_t ra, int16_t si) -> uint32_t {
        return (op << 26) | ((to & 31u) << 21) | ((ra & 31u) << 16) | static_cast<uint16_t>(si);
    };

    // 1. Conditional TW/TD/TWI/TDI (non-triggering continues, triggering traps)
    {
        PpuInterpreter ppu(64u * 1024u);
        auto& s = ppu.State();
        s.gpr[1] = 10ULL;
        s.gpr[2] = 20ULL;
        s.gpr[3] = 0x100000005ULL; // tests 64-bit vs 32-bit comparison

        // Non-triggering sequence
        ppu.WriteBe32(0x00, ppc_xo(4, 1, 2, 4));    // TW  EQ, r1, r2 (10 == 20 -> false)
        ppu.WriteBe32(0x04, ppc_xo(8, 1, 2, 68));   // TD  GT, r1, r2 (10 > 20 -> false)
        ppu.WriteBe32(0x08, ppc_d(3, 4, 3, 5));     // TWI EQ, r3, 5 (32-bit low == 5 -> TRAPS!)
        ppu.WriteBe32(0x0C, ppc_d(2, 4, 3, 5));     // TDI EQ, r3, 5 (64-bit != 5 -> false)

        CHECK(ppu.Step() && s.trap_reason == PpuTrapReason::None, "P19 PPU TW EQ (10,20) does not trap");
        CHECK(ppu.Step() && s.trap_reason == PpuTrapReason::None, "P19 PPU TD GT (10,20) does not trap");
        CHECK(!ppu.Step() && s.trap_reason == PpuTrapReason::TrapInstruction, "P19 PPU TWI EQ 32-bit traps");

        // Reset and verify TDI 64-bit does not trap on 0x100000005 vs 5, then traps on LT signed
        s.trap_reason = PpuTrapReason::None;
        s.cia = 0x0C;
        ppu.WriteBe32(0x10, ppc_d(2, 16, 1, 20));   // TDI LT, r1, 20 (10 < 20 -> TRAPS!)
        CHECK(ppu.Step() && s.trap_reason == PpuTrapReason::None, "P19 PPU TDI EQ 64-bit (0x100000005, 5) does not trap");
        CHECK(!ppu.Step() && s.trap_reason == PpuTrapReason::TrapInstruction, "P19 PPU TDI LT (10, 20) traps");
    }

    // 2. STSWI / LSWI (6 bytes across 2 registers)
    {
        PpuInterpreter ppu(64u * 1024u);
        auto& s = ppu.State();
        s.gpr[5] = 0x200;
        s.gpr[10] = 0x41424344u; // "ABCD"
        s.gpr[11] = 0x45460000u; // "EF\0\0"
        ppu.WriteBe32(0x00, ppc_xo(10, 5, 6, 725)); // STSWI r10, r5, 6
        ppu.WriteBe32(0x04, ppc_xo(12, 5, 6, 597)); // LSWI  r12, r5, 6
        CHECK(ppu.Step(), "P19 PPU STSWI 6 bytes succeeds");
        CHECK(ppu.Step(), "P19 PPU LSWI 6 bytes succeeds");
        CHECK(s.gpr[12] == 0x41424344u && s.gpr[13] == 0x45460000u, "P19 PPU STSWI/LSWI 6-byte round-trip matches");
    }
}

static void test_phase20_prx_cross_module_imports() {
    auto make_be16 = [](std::vector<uint8_t>& v, size_t off, uint16_t x) {
        v[off] = static_cast<uint8_t>(x >> 8);
        v[off + 1] = static_cast<uint8_t>(x & 0xFF);
    };
    auto make_be32 = [](std::vector<uint8_t>& v, size_t off, uint32_t x) {
        v[off] = static_cast<uint8_t>(x >> 24);
        v[off + 1] = static_cast<uint8_t>((x >> 16) & 0xFF);
        v[off + 2] = static_cast<uint8_t>((x >> 8) & 0xFF);
        v[off + 3] = static_cast<uint8_t>(x & 0xFF);
    };
    auto make_be64 = [](std::vector<uint8_t>& v, size_t off, uint64_t x) {
        for (int i = 0; i < 8; ++i) v[off + i] = static_cast<uint8_t>((x >> (56 - i * 8)) & 0xFF);
    };

    auto build_prx = [&](const std::vector<std::tuple<std::string, uint16_t, uint64_t>>& syms) -> std::vector<uint8_t> {
        // ELF64 header (64) + .text (64) + .strtab + .symtab + shdrs (4 * 64)
        std::vector<uint8_t> strtab(1, 0);
        std::vector<uint32_t> name_offs;
        for (const auto& [name, shndx, val] : syms) {
            (void)shndx; (void)val;
            name_offs.push_back(static_cast<uint32_t>(strtab.size()));
            strtab.insert(strtab.end(), name.begin(), name.end());
            strtab.push_back(0);
        }
        const size_t text_off = 64;
        const size_t text_sz = 64;
        const size_t str_off = text_off + text_sz;
        const size_t sym_off = str_off + strtab.size();
        const size_t sym_sz = (1 + syms.size()) * 24;
        const size_t sh_off = sym_off + sym_sz;
        std::vector<uint8_t> elf(sh_off + 4 * 64, 0);

        // Ident: ELF64 big-endian
        elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 2; elf[6] = 1;
        make_be16(elf, 16, 0xFFA4u); // ET_SCE_PPURELOCATABLEEXEC
        make_be16(elf, 18, 21u);     // EM_PPC64
        make_be32(elf, 20, 1u);
        make_be64(elf, 40, sh_off);
        make_be16(elf, 52, 64u);
        make_be16(elf, 58, 64u);
        make_be16(elf, 60, 4u);
        make_be16(elf, 62, 0u);

        // Copy strtab
        std::copy(strtab.begin(), strtab.end(), elf.begin() + static_cast<ptrdiff_t>(str_off));

        // Symtab entries (entry 0 is NULL)
        for (size_t i = 0; i < syms.size(); ++i) {
            const auto& [name, shndx, val] = syms[i];
            (void)name;
            const size_t e = sym_off + (1 + i) * 24;
            make_be32(elf, e + 0, name_offs[i]);
            elf[e + 4] = static_cast<uint8_t>((1u << 4) | 2u); // STB_GLOBAL | STT_FUNC
            make_be16(elf, e + 6, shndx);
            make_be64(elf, e + 8, val);
        }

        // Section 1: .text (SHT_PROGBITS=1, SHF_ALLOC|SHF_EXECINSTR=6)
        const size_t sh1 = sh_off + 1 * 64;
        make_be32(elf, sh1 + 4, 1u);
        make_be64(elf, sh1 + 8, 6u);
        make_be64(elf, sh1 + 16, 0u);
        make_be64(elf, sh1 + 24, text_off);
        make_be64(elf, sh1 + 32, text_sz);

        // Section 2: .strtab (SHT_STRTAB=3)
        const size_t sh2 = sh_off + 2 * 64;
        make_be32(elf, sh2 + 4, 3u);
        make_be64(elf, sh2 + 24, str_off);
        make_be64(elf, sh2 + 32, strtab.size());

        // Section 3: .symtab (SHT_SYMTAB=2, sh_link=2)
        const size_t sh3 = sh_off + 3 * 64;
        make_be32(elf, sh3 + 4, 2u);
        make_be64(elf, sh3 + 24, sym_off);
        make_be64(elf, sh3 + 32, sym_sz);
        make_be32(elf, sh3 + 40, 2u);
        return elf;
    };

    std::vector<uint8_t> mem(64 * 1024, 0);
    PrxLoader loader;

    auto prx_a = build_prx({{"math_helper", 1u, 0x10u}});
    auto prx_b = build_prx({{"math_helper", 0u, 0u}, {"missing_sym", 0u, 0u}});

    auto ra = loader.LoadModule(mem.data(), static_cast<uint32_t>(mem.size()), 0x1000u, prx_a.data(), prx_a.size(), "libmath.prx");
    auto rb = loader.LoadModule(mem.data(), static_cast<uint32_t>(mem.size()), 0x2000u, prx_b.data(), prx_b.size(), "app.prx");
    CHECK(ra.success && rb.success, "P20 PRX load libmath.prx and app.prx");
    CHECK(loader.GetModule(rb.handle)->unresolved_symbols.size() == 2, "P20 app.prx initially has 2 unresolved imports");

    uint32_t found_addr = 0, found_handle = 0;
    CHECK(loader.ResolveExportGlobal("math_helper", found_addr, &found_handle, rb.handle) &&
          found_handle == ra.handle && found_addr == 0x1010u,
          "P20 ResolveExportGlobal finds math_helper in libmath.prx");

    const size_t resolved = loader.ResolveImportsAcrossModules(rb.handle);
    const PrxModule* mod_b = loader.GetModule(rb.handle);
    CHECK(resolved == 1, "P20 ResolveImportsAcrossModules resolved 1 of 2 imports");
    CHECK(mod_b->resolved_imports.count("math_helper") == 1 && mod_b->resolved_imports.at("math_helper") == 0x1010u,
          "P20 app.prx math_helper resolved to 0x1010");
    CHECK(mod_b->unresolved_symbols.size() == 1 && mod_b->unresolved_symbols[0] == "missing_sym",
          "P20 app.prx missing_sym remains honestly unresolved");
}

static void test_phase21_prx_rel24_stub_patching_and_fpscr_rn() {
    auto be16 = [](std::vector<uint8_t>& v, size_t off, uint16_t x) {
        v[off] = static_cast<uint8_t>(x >> 8);
        v[off + 1] = static_cast<uint8_t>(x & 0xFF);
    };
    auto be32 = [](std::vector<uint8_t>& v, size_t off, uint32_t x) {
        v[off] = static_cast<uint8_t>(x >> 24);
        v[off + 1] = static_cast<uint8_t>((x >> 16) & 0xFF);
        v[off + 2] = static_cast<uint8_t>((x >> 8) & 0xFF);
        v[off + 3] = static_cast<uint8_t>(x & 0xFF);
    };
    auto be64 = [](std::vector<uint8_t>& v, size_t off, uint64_t x) {
        for (int i = 0; i < 8; ++i) v[off + i] = static_cast<uint8_t>((x >> (56 - i * 8)) & 0xFF);
    };

    auto build_prx_code = [&](const std::vector<uint32_t>& code,
                              const std::vector<std::tuple<std::string, uint16_t, uint64_t>>& syms,
                              const std::vector<std::tuple<uint64_t, uint32_t, uint32_t, int64_t>>& relas) -> std::vector<uint8_t> {
        std::vector<uint8_t> strtab(1, 0);
        std::vector<uint32_t> name_offs;
        for (const auto& [name, shndx, val] : syms) {
            (void)shndx; (void)val;
            name_offs.push_back(static_cast<uint32_t>(strtab.size()));
            strtab.insert(strtab.end(), name.begin(), name.end());
            strtab.push_back(0);
        }
        const size_t ph_off = 64;
        const size_t text_off = 128; // after ELF64 header (64) + 1 PT_LOAD phdr (56, padded to 64)
        const size_t text_sz = code.size() * 4;
        const size_t str_off = text_off + text_sz;
        const size_t sym_off = str_off + strtab.size();
        const size_t sym_sz = (1 + syms.size()) * 24;
        const size_t rela_off = sym_off + sym_sz;
        const size_t rela_sz = relas.size() * 24;
        const size_t num_sh = relas.empty() ? 4u : 5u;
        const size_t sh_off = rela_off + rela_sz;
        std::vector<uint8_t> elf(sh_off + num_sh * 64, 0);

        elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 2; elf[6] = 1;
        be16(elf, 16, 0xFFA4u); // ET_SCE_PPURELOCATABLEEXEC
        be16(elf, 18, 21u);     // EM_PPC64
        be32(elf, 20, 1u);
        be64(elf, 32, ph_off);  // e_phoff
        be64(elf, 40, sh_off);  // e_shoff
        be16(elf, 52, 64u);     // e_ehsize
        be16(elf, 54, 56u);     // e_phentsize
        be16(elf, 56, 1u);      // e_phnum
        be16(elf, 58, 64u);     // e_shentsize
        be16(elf, 60, static_cast<uint16_t>(num_sh));
        be16(elf, 62, 0u);

        // PT_LOAD (type=1, flags=PF_R|PF_X=5) mapping .text at offset 0 of load_base
        be32(elf, ph_off + 0, 1u);
        be32(elf, ph_off + 4, 5u);
        be64(elf, ph_off + 8, text_off);
        be64(elf, ph_off + 16, 0u);
        be64(elf, ph_off + 24, 0u);
        be64(elf, ph_off + 32, text_sz);
        be64(elf, ph_off + 40, text_sz);
        be64(elf, ph_off + 48, 0x10u);

        for (size_t i = 0; i < code.size(); ++i) be32(elf, text_off + i * 4, code[i]);
        std::copy(strtab.begin(), strtab.end(), elf.begin() + static_cast<ptrdiff_t>(str_off));

        for (size_t i = 0; i < syms.size(); ++i) {
            const auto& [name, shndx, val] = syms[i];
            (void)name;
            const size_t e = sym_off + (1 + i) * 24;
            be32(elf, e + 0, name_offs[i]);
            elf[e + 4] = static_cast<uint8_t>((1u << 4) | 2u); // STB_GLOBAL | STT_FUNC
            be16(elf, e + 6, shndx);
            be64(elf, e + 8, val);
        }
        for (size_t i = 0; i < relas.size(); ++i) {
            const auto& [r_off, r_sym, r_type, r_addend] = relas[i];
            const size_t e = rela_off + i * 24;
            be64(elf, e + 0, r_off);
            be64(elf, e + 8, (static_cast<uint64_t>(r_sym) << 32) | r_type);
            be64(elf, e + 16, static_cast<uint64_t>(r_addend));
        }

        // sh1: .text
        be32(elf, sh_off + 64 + 4, 1u);
        be64(elf, sh_off + 64 + 8, 6u);
        be64(elf, sh_off + 64 + 24, text_off);
        be64(elf, sh_off + 64 + 32, text_sz);
        // sh2: .strtab
        be32(elf, sh_off + 128 + 4, 3u);
        be64(elf, sh_off + 128 + 24, str_off);
        be64(elf, sh_off + 128 + 32, strtab.size());
        // sh3: .symtab
        be32(elf, sh_off + 192 + 4, 2u);
        be64(elf, sh_off + 192 + 24, sym_off);
        be64(elf, sh_off + 192 + 32, sym_sz);
        be32(elf, sh_off + 192 + 40, 2u);
        // sh4: .rela.text
        if (!relas.empty()) {
            be32(elf, sh_off + 256 + 4, 4u);
            be64(elf, sh_off + 256 + 24, rela_off);
            be64(elf, sh_off + 256 + 32, rela_sz);
            be32(elf, sh_off + 256 + 40, 3u);
        }
        return elf;
    };

    // 1. Live cross-PRX R_PPC64_REL24 branch patching + real guest PPU execution
    {
        PpuInterpreter ppu(64u * 1024u);
        uint8_t* mem = ppu.MemoryData();
        const uint32_t mem_sz = static_cast<uint32_t>(ppu.MemorySize());
        PrxLoader loader;

        // libmath.prx: add_42(r3) { return r3 + 42; }
        auto libmath = build_prx_code(
            {0x3863002Au, 0x4E800020u}, // addi r3, r3, 42; blr
            {{"add_42", 1u, 0u}},
            {});
        // app.prx: module_start(r3) { return add_42(r3); } (via R_PPC64_REL24 tail-call b)
        auto app = build_prx_code(
            {0x48000000u, 0x4E800020u}, // b <patched>; blr
            {{"module_start", 1u, 0u}, {"add_42", 0u, 0u}}, // sym 1=module_start, sym 2=add_42
            {{0u, 2u, 10u /* R_PPC64_REL24 */, 0}});

        auto ra = loader.LoadModule(mem, mem_sz, 0x1000u, libmath.data(), libmath.size(), "libmath.prx");
        auto rb = loader.LoadModule(mem, mem_sz, 0x2000u, app.data(), app.size(), "app.prx");
        CHECK(ra.success && rb.success, "P21 loaded libmath.prx and app.prx");
        CHECK(loader.GetModule(rb.handle)->pending_relocs.size() == 1, "P21 queued 1 pending R_PPC64_REL24 reloc");

        const size_t n = loader.ResolveImportsAcrossModules(rb.handle, mem, mem_sz);
        CHECK(n == 1 && loader.GetModule(rb.handle)->pending_relocs.empty(),
              "P21 ResolveImportsAcrossModules patched pending R_PPC64_REL24 reloc");

        uint64_t ret = 0;
        std::string err;
        const bool ok = loader.ExecuteModuleEntry(ppu, rb.handle, loader.GetModule(rb.handle)->init_entry, 100ULL, 0ULL, ret, err);
        if (!(ok && ret == 142ULL)) {
            uint32_t w0 = 0, t0 = 0;
            ppu.ReadBe32(0x2000u, w0);
            ppu.ReadBe32(0x1000u, t0);
            std::printf("P21 diag: ok=%d ret=%llu err='%s' init=0x%x word0=0x%08x target0=0x%08x\n",
                        ok, (unsigned long long)ret, err.c_str(),
                        loader.GetModule(rb.handle)->init_entry, w0, t0);
        }
        CHECK(ok && ret == 142ULL, "P21 live app.prx:module_start(100) -> b libmath.prx:add_42 -> 142");
    }

    // 2. PPU MTFSF FPSCR[RN] rounding mode field tracking (note: WASM hardware only exposes FE_TONEAREST)
    {
        PpuInterpreter ppu(64u * 1024u);
        auto& s = ppu.State();
        // MTFSF fm=0xFF, frB=f1 => (63<<26) | (0xFF<<17) | (1<<11) | (711<<1)
        const uint32_t mtfsf = (63u << 26) | (0xFFu << 17) | (1u << 11) | (711u << 1);
        auto set_rn = [&](uint32_t rn) {
            uint64_t bits = rn;
            std::memcpy(&s.fpr[1], &bits, sizeof(bits));
            ppu.WriteBe32(static_cast<uint32_t>(s.cia), mtfsf);
            return ppu.Step();
        };
        CHECK(set_rn(1u) && (s.fpscr & 3u) == 1u, "P21 MTFSF RN=1 updates FPSCR[RN]");
        CHECK(set_rn(2u) && (s.fpscr & 3u) == 2u, "P21 MTFSF RN=2 updates FPSCR[RN]");
        CHECK(set_rn(3u) && (s.fpscr & 3u) == 3u, "P21 MTFSF RN=3 updates FPSCR[RN]");
        CHECK(set_rn(0u) && (s.fpscr & 3u) == 0u, "P21 MTFSF RN=0 restores FPSCR[RN]");
    }
}

static void test_phase22_spu_control_word_masks() {
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return ((op11 & 0x7FFu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    SpuInterpreter spu;
    auto& s = spu.State();

    // Test ORX, XSWD, XSHW, XSBH
    s.gpr[1].u32[0] = 0x00000080u;
    s.gpr[1].u32[1] = 0x00008000u;
    s.gpr[1].u32[2] = 0xFFFFFFFFu;
    s.gpr[1].u32[3] = 0x00000001u;
    // Test CB*/CH*/CW*/CD*
    s.gpr[2].u32[0] = 0x00000003u;
    s.gpr[3].u32[0] = 0x00000001u;

    const uint32_t prog[] = {
        spu_rr(0x1F0u, 0, 1, 10), // ORX  r10, r1
        spu_rr(0x2A6u, 0, 1, 11), // XSWD r11, r1
        spu_rr(0x2AEu, 0, 1, 12), // XSHW r12, r1
        spu_rr(0x2B6u, 0, 1, 13), // XSBH r13, r1
        spu_rr(0x1F4u, 2, 2, 14), // CBD  r14, 2(r2) -> addr=5 -> t = ~5 & 0xF = 10
        spu_rr(0x1F5u, 0, 2, 15), // CHD  r15, 0(r2) -> addr=3 -> t = (~3 & 0xE)>>1 = 6
        spu_rr(0x1F6u, 0, 2, 16), // CWD  r16, 0(r2) -> addr=3 -> t = (~3 & 0xC)>>2 = 3
        spu_rr(0x1F7u, 0, 2, 17), // CDD  r17, 0(r2) -> addr=3 -> t = (~3 & 0x8)>>3 = 1
        spu_rr(0x1D4u, 3, 2, 18), // CBX  r18, r2, r3 -> addr=4 -> t = ~4 & 0xF = 11
    };
    uint32_t pc = 0x00;
    for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
    for (int i = 0; i < 9; ++i) CHECK(spu.Step(), "P22 SPU step succeeds");

    CHECK(s.gpr[10].u32[0] == 0xFFFFFFFFu && s.gpr[10].u32[1] == 0u, "P22 SPU ORX");
    CHECK(s.gpr[11].u64[0] == 0x0000000000000080ull && s.gpr[11].u64[1] == 0xFFFFFFFFFFFFFFFFull, "P22 SPU XSWD");
    CHECK(s.gpr[12].u32[1] == 0xFFFF8000u && s.gpr[12].u32[3] == 1u, "P22 SPU XSHW");
    CHECK(s.gpr[13].u16[0] == 0xFF80u && s.gpr[13].u16[6] == 1u, "P22 SPU XSBH");
    CHECK(s.gpr[14].u8[10] == 0x03u, "P22 SPU CBD inserts byte mask at index 10");
    CHECK(s.gpr[15].u16[6] == 0x0203u, "P22 SPU CHD inserts halfword mask at index 6");
    CHECK(s.gpr[16].u32[3] == 0x00010203u, "P22 SPU CWD inserts word mask at index 3");
    CHECK(s.gpr[17].u64[1] == 0x0001020304050607ull, "P22 SPU CDD inserts dword mask at index 1");
    CHECK(s.gpr[18].u8[11] == 0x03u, "P22 SPU CBX inserts byte mask at index 11");
}

static void test_phase23_cache_msr_and_spu_sync_halt() {
    auto ppc_xo = [](uint32_t rt, uint32_t ra, uint32_t rb, uint32_t xo) -> uint32_t {
        return (31u << 26) | ((rt & 31u) << 21) | ((ra & 31u) << 16) | ((rb & 31u) << 11) | ((xo & 1023u) << 1);
    };
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return ((op11 & 0x7FFu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };

    // 1. PPU DCBZ (128B zero), cache hints, MFMSR/MTMSR/MTMSRD
    {
        PpuInterpreter ppu(64u * 1024u);
        auto& s = ppu.State();
        std::memset(ppu.MemoryData() + 0x400, 0xAB, 128);
        ppu.MemoryData()[0x3FF] = 0x77;
        ppu.MemoryData()[0x480] = 0x99;
        s.gpr[1] = 0x420; // unaligned within [0x400, 0x480)
        s.gpr[2] = 0x0;

        const uint32_t prog[] = {
            ppc_xo(0, 1, 2, 1014), // DCBZ   r1, r2 -> zeroes [0x400..0x47F]
            ppc_xo(0, 1, 2, 278),  // DCBT
            ppc_xo(0, 1, 2, 246),  // DCBTST
            ppc_xo(0, 1, 2, 86),   // DCBF
            ppc_xo(0, 1, 2, 54),   // DCBST
            ppc_xo(0, 1, 2, 982),  // ICBI
            ppc_xo(5, 0, 0, 83),   // MFMSR  r5
            ppc_xo(5, 0, 0, 146),  // MTMSR  r5
            ppc_xo(5, 0, 0, 178),  // MTMSRD r5
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
        for (int i = 0; i < 9; ++i) CHECK(ppu.Step(), "P23 PPU step succeeds");

        bool all_zero = true;
        for (int i = 0; i < 128; ++i) if (ppu.MemoryData()[0x400 + i] != 0) all_zero = false;
        CHECK(all_zero && ppu.MemoryData()[0x3FF] == 0x77 && ppu.MemoryData()[0x480] == 0x99,
              "P23 PPU DCBZ zeroes exact 128B aligned cache line");
        CHECK(s.gpr[5] != 0ULL, "P23 PPU MFMSR returns non-zero user-mode MSR snapshot");
    }

    // 2. SPU LNOP/SYNC/DSYNC/HBR/NOP/ROTQMBI/HGT/HLGT/HEQ
    {
        SpuInterpreter spu;
        auto& s = spu.State();
        s.gpr[1].u8[0] = 0x02;
        s.gpr[1].u8[1] = 0x81;
        s.gpr[2].u32[0] = static_cast<uint32_t>(-1); // ROTQMBI shift right by 1 bit
        s.gpr[3].u32[0] = 10u;
        s.gpr[4].u32[0] = 20u;

        const uint32_t prog[] = {
            spu_rr(0x001u, 0, 0, 0),  // LNOP
            spu_rr(0x002u, 0, 0, 0),  // SYNC
            spu_rr(0x003u, 0, 0, 0),  // DSYNC
            spu_rr(0x1ACu, 0, 0, 0),  // HBR
            spu_rr(0x201u, 0, 0, 0),  // NOP
            spu_rr(0x1D9u, 2, 1, 10), // ROTQMBI r10, r1, r2 (shift right 1 bit)
            spu_rr(0x258u, 4, 3, 0),  // HGT  r3, r4 (10 > 20 -> false)
            spu_rr(0x2D8u, 4, 3, 0),  // HLGT r3, r4 (10 > 20 -> false)
            spu_rr(0x3D8u, 3, 3, 0),  // HEQ  r3, r3 (10 == 10 -> HALTS!)
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
        for (int i = 0; i < 8; ++i) CHECK(spu.Step(), "P23 SPU non-halting step succeeds");
        CHECK(s.gpr[10].u8[0] == 0x81u && s.gpr[10].u8[1] == 0x40u, "P23 SPU ROTQMBI shifts right 1 bit w/ carry");
        CHECK(!spu.Step() && s.stop_reason == SpuStopReason::StopSignal, "P23 SPU HEQ halts when equal");
    }
}

static void test_phase25_spu_rot_shift_halfword_and_stopd() {
    auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return (op11 << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };

    SpuInterpreter spu;
    auto& s = spu.State();
    s.gpr[1].u32[0] = 0x80000010u; // negative word for ROTMA/ROTMAI
    s.gpr[2].u32[0] = static_cast<uint32_t>(-4); // shift right by 4
    s.gpr[3].u16[0] = 0x8004u; // negative halfword
    s.gpr[4].u16[0] = 2u;      // rotate/shift left by 2
    s.gpr[5].u16[0] = static_cast<uint16_t>(-2); // shift right by 2

    const uint32_t prog[] = {
        spu_rr(0x05Au, 2, 1, 10),    // ROTMA   r10, r1, r2  -> 0xF8000001
        spu_rr(0x07Au, 0x7C, 1, 11), // ROTMAI  r11, r1, -4  -> 0xF8000001
        spu_rr(0x05Cu, 4, 3, 12),    // ROTH    r12, r3, r4  -> 0x0012
        spu_rr(0x07Cu, 2, 3, 13),    // ROTHI   r13, r3, 2   -> 0x0012
        spu_rr(0x05Du, 5, 3, 14),    // ROTHM   r14, r3, r5  -> 0x2001
        spu_rr(0x07Du, 0x7E, 3, 15), // ROTHMI  r15, r3, -2  -> 0x2001
        spu_rr(0x05Eu, 5, 3, 16),    // ROTMAH  r16, r3, r5  -> 0xE001
        spu_rr(0x07Eu, 0x7E, 3, 17), // ROTMAHI r17, r3, -2  -> 0xE001
        spu_rr(0x05Fu, 4, 3, 18),    // SHLH    r18, r3, r4  -> 0x0010
        spu_rr(0x07Fu, 2, 3, 19),    // SHLHI   r19, r3, 2   -> 0x0010
        spu_rr(0x140u, 0, 0, 0),     // STOPD                -> HALTS!
    };
    uint32_t pc = 0x00;
    for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
    for (int i = 0; i < 10; ++i) CHECK(spu.Step(), "P25 SPU step succeeds");
    CHECK(s.gpr[10].u32[0] == 0xF8000001u, "P25 SPU ROTMA sign-extends right shift");
    CHECK(s.gpr[11].u32[0] == 0xF8000001u, "P25 SPU ROTMAI sign-extends right shift");
    CHECK(s.gpr[12].u16[0] == 0x0012u, "P25 SPU ROTH rotates halfword left");
    CHECK(s.gpr[13].u16[0] == 0x0012u, "P25 SPU ROTHI rotates halfword left imm");
    CHECK(s.gpr[14].u16[0] == 0x2001u, "P25 SPU ROTHM logical shift right halfword");
    CHECK(s.gpr[15].u16[0] == 0x2001u, "P25 SPU ROTHMI logical shift right halfword imm");
    CHECK(s.gpr[16].u16[0] == 0xE001u, "P25 SPU ROTMAH arithmetic shift right halfword");
    CHECK(s.gpr[17].u16[0] == 0xE001u, "P25 SPU ROTMAHI arithmetic shift right halfword imm");
    CHECK(s.gpr[18].u16[0] == 0x0010u, "P25 SPU SHLH shifts halfword left");
    CHECK(s.gpr[19].u16[0] == 0x0010u, "P25 SPU SHLHI shifts halfword left imm");
    CHECK(!spu.Step() && s.stop_reason == SpuStopReason::StopSignal, "P25 SPU STOPD halts cleanly");
}

static void test_phase26_vmx_vscr_and_spu_ri10() {
    // 1. PPU VMX/Altivec saturation + VSCR[SAT] + MFVSCR/MTVSCR
    {
        PpuInterpreter ppu(0x10000);
        auto& s = ppu.State();
        auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
            return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
        };
        s.vscr = 0u;
        s.vr[1].u8[0] = 200u; s.vr[2].u8[0] = 100u; // u8 overflow -> 255
        s.vr[1].u16[0] = 60000u; s.vr[2].u16[0] = 10000u; // u16 overflow -> 65535
        s.vr[1].u32[0] = 0xFFFFFFFFu; s.vr[2].u32[0] = 10u; // u32 wrap / sat
        s.vr[3].u32[0] = 0x7FFFFFFFu; s.vr[4].u32[0] = 1u;  // s32 overflow -> INT32_MAX
        s.vr[5].u32[0] = 0u; // for MTVSCR clear

        const uint32_t prog[] = {
            vmx(10, 1, 2, 128u),   // VADDUWM (0x80) -> wraps to 9, SAT unchanged (0)
            vmx(11, 0, 0, 1540u),  // MFVSCR -> 0
            vmx(12, 1, 2, 512u),   // VADDUBS -> 255, SAT=1
            vmx(13, 1, 2, 640u),   // VADDUWS -> 0xFFFFFFFF, SAT=1
            vmx(14, 3, 4, 896u),   // VADDSWS -> 0x7FFFFFFF, SAT=1
            vmx(15, 0, 0, 1540u),  // MFVSCR -> 1
            vmx(0, 0, 5, 1604u),   // MTVSCR 0 -> clears SAT
            vmx(16, 4, 3, 1664u),  // VSUBUWS (1 - INT32_MAX) -> 0, SAT=1
            vmx(17, 0, 0, 1540u),  // MFVSCR -> 1
        };
        uint32_t pc = 0x1000u;
        for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
        s.cia = 0x1000u;
        for (int i = 0; i < 9; ++i) CHECK(ppu.Step(), "P26 VMX step succeeds");
        CHECK(s.vr[10].u32[0] == 9u, "P26 VADDUWM (0x80) wraps modulo 2^32");
        CHECK(s.vr[11].u32[0] == 0u, "P26 MFVSCR reads 0 before saturation");
        CHECK(s.vr[12].u8[0] == 255u, "P26 VADDUBS saturates u8 to 255");
        CHECK(s.vr[13].u32[0] == 0xFFFFFFFFu, "P26 VADDUWS saturates u32");
        CHECK(s.vr[14].u32[0] == 0x7FFFFFFFu, "P26 VADDSWS saturates s32");
        CHECK((s.vr[15].u32[0] & 1u) == 1u, "P26 MFVSCR sees SAT=1");
        CHECK(s.vr[16].u32[0] == 0u, "P26 VSUBUWS saturates underflow to 0");
        CHECK((s.vr[17].u32[0] & 1u) == 1u, "P26 VSUBUWS sets VSCR[SAT] after MTVSCR clear");
    }

    // 2. SPU op8 RI10 immediate compare & halt ops
    {
        SpuInterpreter spu;
        auto& s = spu.State();
        auto spu_ri10 = [](uint32_t op8, int32_t si10, uint32_t ra, uint32_t rt) -> uint32_t {
            return (op8 << 24) | ((static_cast<uint32_t>(si10) & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
        };
        s.gpr[1].u16[0] = static_cast<uint16_t>(-1); // 0xFFFF
        s.gpr[1].u8[0]  = static_cast<uint8_t>(-1);  // 0xFF
        s.gpr[2].u32[0] = 5u;

        const uint32_t prog[] = {
            spu_ri10(0x4Du, -2, 1, 10), // CGTHI  r10, r1, -2  (-1 > -2 -> 0xFFFF)
            spu_ri10(0x4Eu, -2, 1, 11), // CGTBI  r11, r1, -2  (-1 > -2 -> 0xFF)
            spu_ri10(0x5Du, 10, 1, 12), // CLGTHI r12, r1, 10  (0xFFFF > 10 -> 0xFFFF)
            spu_ri10(0x5Eu, 10, 1, 13), // CLGTBI r13, r1, 10  (0xFF > 10 -> 0xFF)
            spu_ri10(0x7Du, -1, 1, 14), // CEQHI  r14, r1, -1  (-1 == -1 -> 0xFFFF)
            spu_ri10(0x7Eu, -1, 1, 15), // CEQBI  r15, r1, -1  (-1 == -1 -> 0xFF)
            spu_ri10(0x4Fu, 10, 2, 0),  // HGTI   r2, 10       (5 > 10 -> false)
            spu_ri10(0x5Fu, 10, 2, 0),  // HLGTI  r2, 10       (5 > 10 -> false)
            spu_ri10(0x7Fu, 5,  2, 0),  // HEQI   r2, 5        (5 == 5 -> HALTS!)
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
        for (int i = 0; i < 8; ++i) CHECK(spu.Step(), "P26 SPU RI10 non-halting step succeeds");
        CHECK(s.gpr[10].u16[0] == 0xFFFFu, "P26 SPU CGTHI signed compare");
        CHECK(s.gpr[11].u8[0] == 0xFFu, "P26 SPU CGTBI signed compare");
        CHECK(s.gpr[12].u16[0] == 0xFFFFu, "P26 SPU CLGTHI unsigned compare");
        CHECK(s.gpr[13].u8[0] == 0xFFu, "P26 SPU CLGTBI unsigned compare");
        CHECK(s.gpr[14].u16[0] == 0xFFFFu, "P26 SPU CEQHI equal halfword");
        CHECK(s.gpr[15].u8[0] == 0xFFu, "P26 SPU CEQBI equal byte");
        CHECK(!spu.Step() && s.stop_reason == SpuStopReason::StopSignal, "P26 SPU HEQI halts when equal");
    }
}

static void test_phase27_vmx_minmax_sub_and_spu_imm_logic() {
    // 1. PPU VMX VMAX*/VMIN*/VSUB*S
    {
        PpuInterpreter ppu(0x10000);
        auto& s = ppu.State();
        auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
            return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
        };
        s.vscr = 0u;
        s.vr[1].u32[0] = 10u;  s.vr[2].u32[0] = 0xFFFFFFF0u;
        s.vr[1].u8[4]  = 5u;   s.vr[2].u8[4]  = 250u;
        s.vr[1].u16[4] = 10u;  s.vr[2].u16[4] = 60000u;
        s.vr[3].u8[0]  = static_cast<uint8_t>(-100); s.vr[4].u8[0] = 100u;
        s.vr[3].u16[1] = static_cast<uint16_t>(-30000); s.vr[4].u16[1] = 30000u;

        const uint32_t prog[] = {
            vmx(10, 1, 2, 0x002u), // VMAXUB -> lane 4: 250
            vmx(11, 1, 2, 0x102u), // VMAXSB -> lane 4: 5 (since 250 is -6 signed)
            vmx(12, 1, 2, 0x202u), // VMINUB -> lane 4: 5
            vmx(13, 1, 2, 0x302u), // VMINSB -> lane 4: 250 (-6)
            vmx(14, 1, 2, 0x082u), // VMAXUW -> lane 0: 0xFFFFFFF0
            vmx(15, 1, 2, 0x182u), // VMAXSW -> lane 0: 10
            vmx(16, 1, 2, 0x600u), // VSUBUBS (5 - 250) -> 0, SAT=1
            vmx(17, 1, 2, 0x640u), // VSUBUHS (10 - 60000) -> 0, SAT=1
            vmx(18, 3, 4, 0x700u), // VSUBSBS (-100 - 100) -> -128 (0x80), SAT=1
            vmx(19, 3, 4, 0x740u), // VSUBSHS (-30000 - 30000) -> -32768 (0x8000), SAT=1
        };
        uint32_t pc = 0x1000u;
        for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
        s.cia = 0x1000u;
        for (int i = 0; i < 10; ++i) CHECK(ppu.Step(), "P27 VMX step succeeds");
        CHECK(s.vr[10].u8[4] == 250u && s.vr[11].u8[4] == 5u, "P27 VMAXUB/VMAXSB");
        CHECK(s.vr[12].u8[4] == 5u && s.vr[13].u8[4] == 250u, "P27 VMINUB/VMINSB");
        CHECK(s.vr[14].u32[0] == 0xFFFFFFF0u && s.vr[15].u32[0] == 10u, "P27 VMAXUW/VMAXSW");
        CHECK(s.vr[16].u8[4] == 0u && s.vr[17].u16[4] == 0u, "P27 VSUBUBS/VSUBUHS saturate to 0");
        CHECK(s.vr[18].u8[0] == 0x80u && s.vr[19].u16[1] == 0x8000u, "P27 VSUBSBS/VSUBSHS saturate to min");
        CHECK((s.vscr & 1u) == 1u, "P27 VSUB*S sets VSCR[SAT]");
    }

    // 2. SPU RI10 logical & halfword arith ops
    {
        SpuInterpreter spu;
        auto& s = spu.State();
        auto spu_ri10 = [](uint32_t op8, int32_t si10, uint32_t ra, uint32_t rt) -> uint32_t {
            return (op8 << 24) | ((static_cast<uint32_t>(si10) & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
        };
        s.gpr[1].u32[0] = 0x000000F0u;
        s.gpr[1].u16[0] = 0x00F0u;
        s.gpr[1].u8[0]  = 0xF0u;

        const uint32_t prog[] = {
            spu_ri10(0x04u, 0x0F, 1, 10), // ORI   -> 0xFF
            spu_ri10(0x05u, 0x0F, 1, 11), // ORHI  -> 0x00FF
            spu_ri10(0x06u, 0x0F, 1, 12), // ORBI  -> 0xFF
            spu_ri10(0x0Du, 0x100, 1, 13),// SFHI  -> 0x0100 - 0x00F0 = 0x0010
            spu_ri10(0x14u, 0x70, 1, 14), // ANDI  -> 0x70
            spu_ri10(0x15u, 0x70, 1, 15), // ANDHI -> 0x0070
            spu_ri10(0x16u, 0x70, 1, 16), // ANDBI -> 0x70
            spu_ri10(0x1Du, 0x10, 1, 17), // AHI   -> 0x0100
            spu_ri10(0x44u, 0xFF, 1, 18), // XORI  -> 0x0F
            spu_ri10(0x45u, 0xFF, 1, 19), // XORHI -> 0x000F
            spu_ri10(0x46u, 0xFF, 1, 20), // XORBI -> 0x0F
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
        for (int i = 0; i < 11; ++i) CHECK(spu.Step(), "P27 SPU RI10 step succeeds");
        CHECK(s.gpr[10].u32[0] == 0xFFu && s.gpr[11].u16[0] == 0xFFu && s.gpr[12].u8[0] == 0xFFu, "P27 SPU ORI/ORHI/ORBI");
        CHECK(s.gpr[13].u16[0] == 0x10u && s.gpr[17].u16[0] == 0x100u, "P27 SPU SFHI/AHI");
        CHECK(s.gpr[14].u32[0] == 0x70u && s.gpr[15].u16[0] == 0x70u && s.gpr[16].u8[0] == 0x70u, "P27 SPU ANDI/ANDHI/ANDBI");
        CHECK(s.gpr[18].u32[0] == 0x0Fu && s.gpr[19].u16[0] == 0x0Fu && s.gpr[20].u8[0] == 0x0Fu, "P27 SPU XORI/XORHI/XORBI");
    }
}

static void test_phase28_vmx_wrap_merge_and_spu_half_cmp() {
    // 1. PPU VMX wrapping add/sub + merge ops
    {
        PpuInterpreter ppu(0x10000);
        auto& s = ppu.State();
        auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
            return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
        };
        s.vr[1].u32[0] = 1u; s.vr[1].u32[1] = 2u; s.vr[1].u32[2] = 3u; s.vr[1].u32[3] = 4u;
        s.vr[2].u32[0] = 10u; s.vr[2].u32[1] = 20u; s.vr[2].u32[2] = 30u; s.vr[2].u32[3] = 40u;

        const uint32_t prog[] = {
            vmx(10, 1, 2, 0x000u), // VADDUBM
            vmx(11, 1, 2, 0x040u), // VADDUHM
            vmx(12, 1, 2, 0x400u), // VSUBUBM (1 - 10 = 0xF7)
            vmx(13, 1, 2, 0x440u), // VSUBUHM (1 - 10 = 0xFFF7)
            vmx(14, 1, 2, 0x480u), // VSUBUWM (1 - 10 = 0xFFFFFFF7)
            vmx(15, 1, 2, 0x08Cu), // VMRGHW -> [4, 40, 3, 30] in [3,2,1,0]
            vmx(16, 1, 2, 0x18Cu), // VMRGLW -> [2, 20, 1, 10] in [3,2,1,0]
        };
        uint32_t pc = 0x1000u;
        for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
        s.cia = 0x1000u;
        for (int i = 0; i < 7; ++i) CHECK(ppu.Step(), "P28 VMX step succeeds");
        CHECK(s.vr[10].u8[0] == 11u && s.vr[11].u16[0] == 11u, "P28 VADDUBM/VADDUHM");
        CHECK(s.vr[12].u8[0] == 0xF7u && s.vr[13].u16[0] == 0xFFF7u && s.vr[14].u32[0] == 0xFFFFFFF7u, "P28 VSUBUBM/VSUBUHM/VSUBUWM wrap");
        CHECK(s.vr[15].u32[3] == 4u && s.vr[15].u32[2] == 40u && s.vr[15].u32[1] == 3u && s.vr[15].u32[0] == 30u, "P28 VMRGHW");
        CHECK(s.vr[16].u32[3] == 2u && s.vr[16].u32[2] == 20u && s.vr[16].u32[1] == 1u && s.vr[16].u32[0] == 10u, "P28 VMRGLW");
    }

    // 2. SPU EQV (0x249), CGTH (0x248), CLGTH (0x2C8), CEQH (0x3C8), GB (0x1B0)
    {
        SpuInterpreter spu;
        auto& s = spu.State();
        auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
            return (op11 << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
        };
        s.gpr[1].u16[0] = 0xFFFFu; // -1 signed, 65535 unsigned
        s.gpr[2].u16[0] = 0x0001u;
        s.gpr[3].u32[0] = 0xF0F0F0F0u;
        s.gpr[4].u32[0] = 0xF0F00F0Fu;
        s.gpr[5].u32[0] = 1u; s.gpr[5].u32[1] = 0u; s.gpr[5].u32[2] = 1u; s.gpr[5].u32[3] = 1u; // bits = 0b1101 = 13

        const uint32_t prog[] = {
            spu_rr(0x249u, 4, 3, 10), // EQV   -> ~(0x0000FFFF) = 0xFFFF0000
            spu_rr(0x248u, 2, 1, 11), // CGTH  -> (-1 > 1) = 0x0000
            spu_rr(0x2C8u, 2, 1, 12), // CLGTH -> (65535 > 1) = 0xFFFF
            spu_rr(0x3C8u, 1, 1, 13), // CEQH  -> 0xFFFF
            spu_rr(0x1B0u, 0, 5, 14), // GB    -> 13
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
        for (int i = 0; i < 5; ++i) CHECK(spu.Step(), "P28 SPU step succeeds");
        CHECK(s.gpr[10].u32[0] == 0xFFFF0000u, "P28 SPU EQV (0x249)");
        CHECK(s.gpr[11].u16[0] == 0x0000u && s.gpr[12].u16[0] == 0xFFFFu, "P28 SPU CGTH/CLGTH");
        CHECK(s.gpr[13].u16[0] == 0xFFFFu && s.gpr[14].u32[0] == 13u, "P28 SPU CEQH/GB");
    }
}

static void test_phase29_vmx_cmp_splat_shift_and_fixes() {
    PpuInterpreter ppu(0x10000);
    auto& s = ppu.State();
    auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
    };
    s.vr[1].u8[15] = 0x12u; s.vr[2].u8[15] = 0x12u; // BE byte 0 equal
    s.vr[1].u8[14] = 0x34u; s.vr[2].u8[14] = 0x56u; // BE byte 1 unequal
    s.vr[3].u16[7] = 0xABCDu; s.vr[4].u16[7] = 0xABCDu; // BE halfword 0 equal
    s.vr[5].u32[3] = 0x00000080u; s.vr[6].u32[3] = 4u; // shift by 4
    s.vr[7].f32[0] = 3.5f; s.vr[8].f32[0] = 3.5f;
    s.vr[7].f32[1] = 1.0f; s.vr[8].f32[1] = 2.0f;

    const uint32_t prog[] = {
        vmx(10, 1, 2, 0x006u),  // VCMPEQUB
        vmx(11, 3, 4, 0x046u),  // VCMPEQUH
        vmx(12, 3, 3, 0x086u),  // VCMPEQUW
        vmx(13, 7, 8, 0x0C6u),  // VCMPEQFP (fixed from 0x006)
        vmx(14, 5, 6, 0x104u),  // VSLB
        vmx(15, 5, 6, 0x144u),  // VSLH
        vmx(16, 5, 6, 0x204u),  // VSRB
        vmx(17, 0, 1, 0x20Cu),  // VSPLTB lane 0 (BE u8[15] = 0x12)
        vmx(18, 5, 6, 0x244u),  // VSRH
        vmx(19, 0, 3, 0x24Cu),  // VSPLTH lane 0 (BE u16[7] = 0xABCD)
        vmx(20, 5, 6, 0x284u),  // VSRW (fixed from 0x2C4)
        vmx(21, 0x1F, 0, 0x30Cu), // VSPLTISB -1 -> 0xFF
        vmx(22, 0x1F, 0, 0x34Cu), // VSPLTISH -1 -> 0xFFFF
        vmx(23, 0x1E, 0, 0x38Cu), // VSPLTISW -2 -> 0xFFFFFFFE
    };
    uint32_t pc = 0x1000u;
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
    s.cia = 0x1000u;
    for (int i = 0; i < 14; ++i) CHECK(ppu.Step(), "P29 VMX step succeeds");
    CHECK(s.vr[10].u8[15] == 0xFFu && s.vr[10].u8[14] == 0x00u, "P29 VCMPEQUB (0x006)");
    CHECK(s.vr[11].u16[7] == 0xFFFFu, "P29 VCMPEQUH (0x046)");
    CHECK(s.vr[12].u32[0] == 0xFFFFFFFFu, "P29 VCMPEQUW (0x086)");
    CHECK(s.vr[13].u32[0] == 0xFFFFFFFFu && s.vr[13].u32[1] == 0u, "P29 VCMPEQFP (0x0C6)");
    CHECK(s.vr[14].u8[12] == 0x00u && s.vr[15].u16[6] == 0x0800u, "P29 VSLB/VSLH");
    CHECK(s.vr[16].u8[12] == 0x08u && s.vr[18].u16[6] == 0x0008u, "P29 VSRB/VSRH");
    CHECK(s.vr[17].u8[0] == 0x12u && s.vr[17].u8[15] == 0x12u, "P29 VSPLTB");
    CHECK(s.vr[19].u16[0] == 0xABCDu && s.vr[19].u16[7] == 0xABCDu, "P29 VSPLTH");
    CHECK(s.vr[20].u32[3] == 0x00000008u, "P29 VSRW (0x284)");
    CHECK(s.vr[21].u8[0] == 0xFFu && s.vr[22].u16[0] == 0xFFFFu && s.vr[23].u32[0] == 0xFFFFFFFEu, "P29 VSPLTISB/H/W signed imm");
}

static void test_phase30_vmx_perm_rot_sra_and_spu_mpy() {
    // 1. PPU VMX VPERM, VSLDOI, VRLB/H/W, VSRAB/H/W
    {
        PpuInterpreter ppu(0x10000);
        auto& s = ppu.State();
        auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
            return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
        };
        auto vmx4 = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t vc, uint32_t xo6) -> uint32_t {
            return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | ((vc & 31u) << 6) | (xo6 & 0x3Fu);
        };
        for (int i = 0; i < 16; ++i) {
            s.vr[1].u8[15 - i] = static_cast<uint8_t>(0x10 + i);
            s.vr[2].u8[15 - i] = static_cast<uint8_t>(0x20 + i);
        }
        s.vr[3].u8[0] = 0u;  // va[0] -> 0x10
        s.vr[3].u8[1] = 16u; // vb[0] -> 0x20
        s.vr[4].u32[0] = 0x80000001u; s.vr[5].u32[0] = 1u;
        s.vr[4].u16[2] = 0x8001u;     s.vr[5].u16[2] = 1u;
        s.vr[4].u8[8]  = 0x81u;       s.vr[5].u8[8]  = 1u;

        const uint32_t prog[] = {
            vmx4(10, 1, 2, 3, 43u), // VPERM
            vmx4(11, 1, 2, 4, 44u), // VSLDOI shb=4
            vmx(12, 4, 5, 0x004u),  // VRLB
            vmx(13, 4, 5, 0x044u),  // VRLH
            vmx(14, 4, 5, 0x084u),  // VRLW
            vmx(15, 4, 5, 0x304u),  // VSRAB
            vmx(16, 4, 5, 0x344u),  // VSRAH
            vmx(17, 4, 5, 0x384u),  // VSRAW
        };
        uint32_t pc = 0x1000u;
        for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
        s.cia = 0x1000u;
        for (int i = 0; i < 8; ++i) CHECK(ppu.Step(), "P30 VMX step succeeds");
        CHECK(s.vr[10].u8[0] == 0x10u && s.vr[10].u8[1] == 0x20u, "P30 VPERM selects from va||vb");
        CHECK(s.vr[11].u8[15] == 0x14u && s.vr[11].u8[0] == 0x23u, "P30 VSLDOI shifts octet left by 4");
        CHECK(s.vr[12].u8[8] == 0x03u && s.vr[13].u16[2] == 0x0003u && s.vr[14].u32[0] == 0x00000003u, "P30 VRLB/H/W rotate left");
        CHECK(s.vr[15].u8[8] == 0xC0u && s.vr[16].u16[2] == 0xC000u && s.vr[17].u32[0] == 0xC0000000u, "P30 VSRAB/H/W sign-extend");
    }

    // 2. SPU MPYHHU, MPYHHA, MPYHHAU
    {
        SpuInterpreter spu;
        auto& s = spu.State();
        auto spu_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
            return (op11 << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
        };
        s.gpr[1].u32[0] = 0xFFFF0000u; // hi = -1 signed, 65535 unsigned
        s.gpr[2].u32[0] = 0x00030000u; // hi = 3
        s.gpr[11].u32[0] = 10u;
        s.gpr[12].u32[0] = 10u;

        const uint32_t prog[] = {
            spu_rr(0x3CEu, 2, 1, 10), // MPYHHU  -> 65535 * 3 = 196605
            spu_rr(0x346u, 2, 1, 11), // MPYHHA  -> 10 + (-1 * 3) = 7
            spu_rr(0x34Eu, 2, 1, 12), // MPYHHAU -> 10 + (65535 * 3) = 196615
        };
        uint32_t pc = 0x00;
        for (uint32_t insn : prog) { spu.WriteLsBe32(pc, insn); pc += 4; }
        for (int i = 0; i < 3; ++i) CHECK(spu.Step(), "P30 SPU MPY step succeeds");
        CHECK(s.gpr[10].u32[0] == 196605u, "P30 SPU MPYHHU");
        CHECK(s.gpr[11].s32[0] == 7, "P30 SPU MPYHHA");
        CHECK(s.gpr[12].u32[0] == 196615u, "P30 SPU MPYHHAU");
    }
}

static void test_phase31_vmx_vcmpgt() {
    PpuInterpreter ppu(0x10000);
    auto& s = ppu.State();
    auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
    };
    s.vr[1].u32[0] = 0xFFFFFFFFu; s.vr[2].u32[0] = 1u; // -1 signed, MAX unsigned

    const uint32_t prog[] = {
        vmx(10, 1, 2, 0x206u), // VCMPGTUB (0xFF > 0x01 -> 0xFF)
        vmx(11, 1, 2, 0x246u), // VCMPGTUH (0xFFFF > 0x0001 -> 0xFFFF)
        vmx(12, 1, 2, 0x286u), // VCMPGTUW (MAX > 1 -> 0xFFFFFFFF)
        vmx(13, 1, 2, 0x306u), // VCMPGTSB (-1 > 1 -> 0x00)
        vmx(14, 1, 2, 0x346u), // VCMPGTSH (-1 > 1 -> 0x0000)
        vmx(15, 1, 2, 0x386u), // VCMPGTSW (-1 > 1 -> 0x00000000)
    };
    uint32_t pc = 0x1000u;
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
    s.cia = 0x1000u;
    for (int i = 0; i < 6; ++i) CHECK(ppu.Step(), "P31 VCMPGT step succeeds");
    CHECK(s.vr[10].u8[0] == 0xFFu && s.vr[11].u16[0] == 0xFFFFu && s.vr[12].u32[0] == 0xFFFFFFFFu, "P31 VCMPGTU B/H/W");
    CHECK(s.vr[13].u8[0] == 0x00u && s.vr[14].u16[0] == 0x0000u && s.vr[15].u32[0] == 0x00000000u, "P31 VCMPGTS B/H/W");
}

static void test_phase32_vmx_fp_estimates() {
    PpuInterpreter ppu(0x10000);
    auto& s = ppu.State();
    auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
    };
    s.vr[1].f32[0] = 4.0f;
    s.vr[1].f32[1] = 0.0f;
    s.vr[1].f32[2] = -0.0f;
    s.vr[1].f32[3] = -4.0f;

    const uint32_t prog[] = {
        vmx(10, 0, 1, 0x10Au), // VREFP
        vmx(11, 0, 1, 0x14Au), // VRSQRTEFP
        vmx(12, 0, 1, 0x18Au), // VEXPTEFP
        vmx(13, 0, 1, 0x1CAu), // VLOGEFP
    };
    uint32_t pc = 0x1000u;
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
    s.cia = 0x1000u;
    for (int i = 0; i < 4; ++i) CHECK(ppu.Step(), "P32 VMX FP est step succeeds");
    CHECK(std::fabs(s.vr[10].f32[0] - 0.25f) < 1e-4f, "P32 VREFP(4.0) ~= 0.25");
    CHECK(std::isinf(s.vr[10].f32[1]) && !std::signbit(s.vr[10].f32[1]), "P32 VREFP(+0) = +Inf");
    CHECK(std::isinf(s.vr[10].f32[2]) && std::signbit(s.vr[10].f32[2]), "P32 VREFP(-0) = -Inf");
    CHECK(std::fabs(s.vr[11].f32[0] - 0.5f) < 1e-4f && std::isnan(s.vr[11].f32[3]), "P32 VRSQRTEFP(4.0)=0.5, (-4)=NaN");
    CHECK(std::fabs(s.vr[12].f32[0] - 16.0f) < 1e-3f && std::fabs(s.vr[12].f32[1] - 1.0f) < 1e-4f, "P32 VEXPTEFP(4)=16, (0)=1");
    CHECK(std::fabs(s.vr[13].f32[0] - 2.0f) < 1e-4f && std::isinf(s.vr[13].f32[1]) && std::isnan(s.vr[13].f32[3]), "P32 VLOGEFP(4)=2, (0)=-Inf, (-4)=NaN");
}

static void test_phase33_vmx_pack_unpack() {
    PpuInterpreter ppu(0x10000);
    auto& s = ppu.State();
    auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
    };
    s.vscr = 0u;
    s.vr[1].u16[0] = 300u; s.vr[2].u16[0] = 42u;
    s.vr[3].u32[0] = 70000u; s.vr[4].u32[0] = 100u;
    s.vr[5].u16[0] = static_cast<uint16_t>(-200); s.vr[6].u16[0] = 50u;
    s.vr[7].u32[0] = static_cast<uint32_t>(-40000); s.vr[8].u32[0] = 123u;
    s.vr[9].u8[8]  = 0xFEu; // -2 signed in high half
    s.vr[9].u8[0]  = 0xFDu; // -3 signed in low half
    s.vr[9].u16[5] = 0x8421u; // RGB5551: a=1, r=1, g=1, b=1 (non-overlapping w/ u8[8])

    const uint32_t prog[] = {
        vmx(10, 1, 2, 0x08Eu), // VPKUHUS
        vmx(11, 3, 4, 0x0CEu), // VPKUWUS
        vmx(12, 5, 6, 0x18Eu), // VPKSHSS
        vmx(13, 7, 8, 0x1CEu), // VPKSWSS
        vmx(14, 0, 9, 0x20Eu), // VUPKHSB
        vmx(15, 0, 9, 0x28Eu), // VUPKLSB
        vmx(16, 0, 9, 0x24Eu), // VUPKHSH
        vmx(17, 0, 9, 0x2CEu), // VUPKLSH
        vmx(18, 0, 9, 0x34Eu), // VUPKHPX
        vmx(19, 0, 9, 0x3CEu), // VUPKLPX
    };
    uint32_t pc = 0x1000u;
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
    s.cia = 0x1000u;
    for (int i = 0; i < 10; ++i) CHECK(ppu.Step(), "P33 VMX pack/unpack step succeeds");
    CHECK(s.vr[10].u8[8] == 255u && s.vr[10].u8[0] == 42u, "P33 VPKUHUS");
    CHECK(s.vr[11].u16[4] == 65535u && s.vr[11].u16[0] == 100u, "P33 VPKUWUS");
    CHECK(s.vr[12].u8[8] == 0x80u && s.vr[12].u8[0] == 50u, "P33 VPKSHSS");
    CHECK(s.vr[13].u16[4] == 0x8000u && s.vr[13].u16[0] == 123u, "P33 VPKSWSS");
    CHECK(static_cast<int16_t>(s.vr[14].u16[0]) == -2 && static_cast<int16_t>(s.vr[15].u16[0]) == -3, "P33 VUPKHSB/VUPKLSB");
    CHECK((s.vr[18].u32[1] & 0x01010101u) == 0x01010101u, "P33 VUPKHPX");
    CHECK((s.vscr & 1u) == 1u, "P33 VPK* sets VSCR[SAT]");
}

static void test_phase34_vmx_logic_sel_and_pack_shift() {
    PpuInterpreter ppu(0x10000);
    auto& s = ppu.State();
    auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
    };
    auto vmx4 = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t vc, uint32_t xo6) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | ((vc & 31u) << 6) | (xo6 & 0x3Fu);
    };
    s.vscr = 0u;
    s.vr[1].u16[0] = 0x1234u; s.vr[2].u16[0] = 0x5678u;
    s.vr[3].u16[0] = static_cast<uint16_t>(-5); s.vr[4].u16[0] = 500u;
    s.vr[5].u32[0] = 0xF0F00F0Fu; s.vr[6].u32[0] = 0x0FF0F0F0u; s.vr[7].u32[0] = 0xFFFF0000u;
    s.vr[8].u8[0] = 0x81u; s.vr[9].u8[0] = 1u;

    const uint32_t prog[] = {
        vmx(10, 1, 2, 0x00Eu),  // VPKUHUM
        vmx(11, 3, 4, 0x10Eu),  // VPKSHUS
        vmx(12, 5, 6, 0x404u),  // VAND
        vmx(13, 5, 6, 0x444u),  // VANDC
        vmx(14, 5, 6, 0x484u),  // VOR
        vmx(15, 5, 6, 0x4C4u),  // VXOR
        vmx(16, 5, 6, 0x504u),  // VNOR
        vmx4(17, 5, 6, 7, 42u), // VSEL
        vmx(18, 8, 9, 0x1C4u),  // VSL by 1
        vmx(19, 8, 9, 0x2C4u),  // VSR by 1
    };
    uint32_t pc = 0x1000u;
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
    s.cia = 0x1000u;
    for (int i = 0; i < 10; ++i) CHECK(ppu.Step(), "P34 VMX step succeeds");
    CHECK(s.vr[10].u8[8] == 0x34u && s.vr[10].u8[0] == 0x78u, "P34 VPKUHUM");
    CHECK(s.vr[11].u8[8] == 0u && s.vr[11].u8[0] == 255u && (s.vscr & 1u) == 1u, "P34 VPKSHUS + VSCR[SAT]");
    CHECK(s.vr[12].u32[0] == 0x00F00000u && s.vr[13].u32[0] == 0xF0000F0Fu, "P34 VAND/VANDC");
    CHECK(s.vr[14].u32[0] == 0xFFF0FFFFu && s.vr[15].u32[0] == 0xFF00FFFFu && s.vr[16].u32[0] == 0x000F0000u, "P34 VOR/VXOR/VNOR");
    CHECK(s.vr[17].u32[0] == 0x0FF00F0Fu, "P34 VSEL");
    CHECK(s.vr[18].u8[0] == 0x02u && s.vr[18].u8[1] == 0x01u, "P34 VSL carry across byte");
    CHECK(s.vr[19].u8[0] == 0x40u, "P34 VSR shifts right");
}

static void test_phase35_vmx_fp_round_convert() {
    PpuInterpreter ppu(0x10000);
    auto& s = ppu.State();
    auto vmx = [](uint32_t vd, uint32_t va, uint32_t vb, uint32_t xo) -> uint32_t {
        return (4u << 26) | ((vd & 31u) << 21) | ((va & 31u) << 16) | ((vb & 31u) << 11) | (xo & 0x7FFu);
    };
    s.vscr = 0u;
    s.vr[1].f32[0] = 2.7f; s.vr[1].f32[1] = -2.7f; s.vr[1].f32[2] = NAN; s.vr[1].f32[3] = 1e20f;
    s.vr[2].u32[0] = 8u;   s.vr[3].u32[0] = static_cast<uint32_t>(-8);

    const uint32_t prog[] = {
        vmx(10, 0, 1, 0x20Au), // VRFIN
        vmx(11, 0, 1, 0x24Au), // VRFIZ
        vmx(12, 0, 1, 0x28Au), // VRFIP
        vmx(13, 0, 1, 0x2CAu), // VRFIM
        vmx(14, 1, 2, 0x30Au), // VCFUX uimm=1 (8 * 0.5 = 4.0)
        vmx(15, 1, 3, 0x34Au), // VCFSX uimm=1 (-8 * 0.5 = -4.0)
        vmx(16, 1, 1, 0x38Au), // VCTUXS uimm=1 (2.7*2=5, -2.7*2->0 sat, NaN->0 sat, 1e20->MAX sat)
        vmx(17, 1, 1, 0x3CAu), // VCTSXS uimm=1 (2.7*2=5, -2.7*2=-5, NaN->0 sat, 1e20->INT32_MAX sat)
    };
    uint32_t pc = 0x1000u;
    for (uint32_t insn : prog) { ppu.WriteBe32(pc, insn); pc += 4; }
    s.cia = 0x1000u;
    for (int i = 0; i < 8; ++i) CHECK(ppu.Step(), "P35 VMX FP round/convert step succeeds");
    CHECK(s.vr[10].f32[0] == 3.0f && s.vr[10].f32[1] == -3.0f, "P35 VRFIN");
    CHECK(s.vr[11].f32[0] == 2.0f && s.vr[11].f32[1] == -2.0f, "P35 VRFIZ");
    CHECK(s.vr[12].f32[0] == 3.0f && s.vr[12].f32[1] == -2.0f, "P35 VRFIP");
    CHECK(s.vr[13].f32[0] == 2.0f && s.vr[13].f32[1] == -3.0f, "P35 VRFIM");
    CHECK(s.vr[14].f32[0] == 4.0f && s.vr[15].f32[0] == -4.0f, "P35 VCFUX/VCFSX");
    CHECK(s.vr[16].u32[0] == 5u && s.vr[16].u32[1] == 0u && s.vr[16].u32[2] == 0u && s.vr[16].u32[3] == 0xFFFFFFFFu, "P35 VCTUXS");
    CHECK(s.vr[17].u32[0] == 5u && static_cast<int32_t>(s.vr[17].u32[1]) == -5 && s.vr[17].u32[2] == 0u && s.vr[17].u32[3] == 0x7FFFFFFFu, "P35 VCTSXS");
    CHECK((s.vscr & 1u) == 1u, "P35 VCT*XS sets VSCR[SAT]");
}

static void test_phase36_spu_op11_expansion() {
    auto enc_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return (op11 << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };

    SpuInterpreter spu;
    auto run_one = [&](uint32_t insn, uint32_t pc = 0x100u) {
        spu.WriteLsBe32(pc, insn);
        spu.State().pc = pc;
        spu.State().npc = pc + 4u;
        spu.Step();
    };

    // BIZ (0x128) & BINZ (0x129)
    spu.State().gpr[1].u32[0] = 0x200u;
    spu.State().gpr[2].u32[0] = 0u;
    run_one(enc_rr(0x128u, 0, 1, 2), 0x100u);
    CHECK(spu.State().npc == 0x200u, "SPU BIZ branches when word==0");

    spu.State().gpr[2].u32[0] = 7u;
    run_one(enc_rr(0x128u, 0, 1, 2), 0x100u);
    CHECK(spu.State().npc == 0x104u, "SPU BIZ falls through when word!=0");

    run_one(enc_rr(0x129u, 0, 1, 2), 0x100u);
    CHECK(spu.State().npc == 0x200u, "SPU BINZ branches when word!=0");

    // BIHZ (0x12A) & BIHNZ (0x12B)
    spu.State().gpr[2].u32[0] = 0xFFFF0000u; // u16[0] == 0
    run_one(enc_rr(0x12Au, 0, 1, 2), 0x100u);
    CHECK(spu.State().npc == 0x200u, "SPU BIHZ branches when halfword==0");

    spu.State().gpr[2].u32[0] = 0x00000001u; // u16[0] == 1
    run_one(enc_rr(0x12Bu, 0, 1, 2), 0x100u);
    CHECK(spu.State().npc == 0x200u, "SPU BIHNZ branches when halfword!=0");

    // BISL (0x1A9)
    spu.State().gpr[3] = V128{};
    run_one(enc_rr(0x1A9u, 0, 1, 3), 0x100u);
    CHECK(spu.State().npc == 0x200u && spu.State().gpr[3].u32[0] == 0x104u,
                "SPU BISL branches and saves return address");

    // ROTQMBYI (0x1FD) — shift right by 4 bytes (i7 = -4 = 0x7C)
    for (uint8_t i = 0; i < 16; ++i) spu.State().gpr[4].u8[i] = static_cast<uint8_t>(i + 1);
    run_one(enc_rr(0x1FDu, 0x7Cu, 4, 5), 0x100u);
    CHECK(spu.State().gpr[5].u8[0] == 5u && spu.State().gpr[5].u8[11] == 16u &&
                spu.State().gpr[5].u8[12] == 0u,
                "SPU ROTQMBYI shifts right by 4 bytes with zero fill");

    // CGX (0x342)
    spu.State().gpr[6].u32[0] = 0xFFFFFFFFu;
    spu.State().gpr[7].u32[0] = 0u;
    spu.State().gpr[8].u32[0] = 1u; // carry in
    run_one(enc_rr(0x342u, 7, 6, 8), 0x100u);
    CHECK(spu.State().gpr[8].u32[0] == 1u, "SPU CGX propagates carry");

    // BGX (0x343)
    spu.State().gpr[6].u32[0] = 5u;
    spu.State().gpr[7].u32[0] = 5u;
    spu.State().gpr[8].u32[0] = 1u; // no borrow in
    run_one(enc_rr(0x343u, 7, 6, 8), 0x100u);
    CHECK(spu.State().gpr[8].u32[0] == 1u, "SPU BGX b>=a with carry_in=1 => 1");

    // MPYS (0x3C7)
    spu.State().gpr[6].u32[0] = 0x4000u; // 16384
    spu.State().gpr[7].u32[0] = 0x4000u; // 16384
    run_one(enc_rr(0x3C7u, 7, 6, 9), 0x100u);
    CHECK(spu.State().gpr[9].s32[0] == 4096, "SPU MPYS (16384*16384)>>16 == 4096");

    // FCMGT (0x2CA) & FCMEQ (0x3CA) including NaN
    spu.State().gpr[10].f32[0] = -3.0f;
    spu.State().gpr[11].f32[0] = 2.0f;
    spu.State().gpr[10].f32[1] = -2.5f;
    spu.State().gpr[11].f32[1] = 2.5f;
    spu.State().gpr[10].f32[2] = std::numeric_limits<float>::quiet_NaN();
    spu.State().gpr[11].f32[2] = 1.0f;
    run_one(enc_rr(0x2CAu, 11, 10, 12), 0x100u);
    CHECK(spu.State().gpr[12].u32[0] == 0xFFFFFFFFu && spu.State().gpr[12].u32[1] == 0u &&
                spu.State().gpr[12].u32[2] == 0u,
                "SPU FCMGT compares magnitudes and rejects NaN");

    run_one(enc_rr(0x3CAu, 11, 10, 13), 0x100u);
    CHECK(spu.State().gpr[13].u32[0] == 0u && spu.State().gpr[13].u32[1] == 0xFFFFFFFFu &&
                spu.State().gpr[13].u32[2] == 0u,
                "SPU FCMEQ compares magnitudes and rejects NaN");

    // FI (0x3D4)
    run_one(enc_rr(0x3D4u, 11, 10, 14), 0x100u);
    CHECK(spu.State().gpr[14].f32[0] == 2.0f && spu.State().gpr[14].f32[1] == 2.5f,
                "SPU FI returns estimate operand");
}

static void test_phase37_spu_channels_mfc() {
    auto enc_ch = [](uint32_t op11, uint32_t ch, uint32_t rt) -> uint32_t {
        return (op11 << 21) | ((ch & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    SpuInterpreter spu;
    auto run_one = [&](uint32_t insn, uint32_t pc = 0x100u) {
        spu.WriteLsBe32(pc, insn);
        spu.State().pc = pc;
        spu.State().npc = pc + 4u;
        spu.Step();
    };

    // SPU_WrDec (7) / SPU_RdDec (8)
    spu.State().gpr[1].u32[0] = 0x12345678u;
    run_one(enc_ch(0x10Du, SPU_WrDec, 1));
    run_one(enc_ch(0x00Du, SPU_RdDec, 2));
    CHECK(spu.State().gpr[2].u32[0] == 0x12345678u, "SPU DEC channel round-trip");

    // SPU_WrEventMask (1) / SPU_RdEventMask (11)
    spu.State().gpr[1].u32[0] = 0x00000511u;
    run_one(enc_ch(0x10Du, 1u, 1));
    run_one(enc_ch(0x00Du, SPU_RdEventMask, 2));
    CHECK(spu.State().gpr[2].u32[0] == 0x00000511u, "SPU EventMask channel round-trip");

    // MFC_WrTagMask (22) / MFC_RdTagMask (12) / masked MFC_RdTagStat (24)
    spu.State().mfc_tag_status = 0b1010u;
    spu.State().gpr[1].u32[0] = 0b0011u;
    run_one(enc_ch(0x10Du, 22u, 1));
    run_one(enc_ch(0x00Du, MFC_RdTagMask, 2));
    CHECK(spu.State().gpr[2].u32[0] == 0b0011u, "MFC TagMask channel round-trip");
    run_one(enc_ch(0x00Du, MFC_RdTagStat, 3));
    CHECK(spu.State().gpr[3].u32[0] == 0b0010u, "MFC RdTagStat applies tag mask");

    // MFC_WrTagUpdate (23)
    spu.State().gpr[1].u32[0] = 2u;
    run_one(enc_ch(0x10Du, MFC_WrTagUpdate, 1));
    CHECK(spu.State().mfc_tag_update_mode == 2u, "MFC WrTagUpdate records mode");

    // SPU_WrOutIntrMbox (30) & RCHCNT
    run_one(enc_ch(0x00Fu, SPU_WrOutIntrMbox, 4));
    CHECK(spu.State().gpr[4].u32[0] == 1u, "SPU OutIntrMbox RCHCNT initially 1 free slot");
    spu.State().gpr[1].u32[0] = 0xCAFEBABEu;
    run_one(enc_ch(0x10Du, SPU_WrOutIntrMbox, 1));
    CHECK(spu.State().out_intr_mbox == 0xCAFEBABEu && spu.State().out_intr_mbox_count == 1u,
          "SPU WrOutIntrMbox stores value");
    run_one(enc_ch(0x00Fu, SPU_WrOutIntrMbox, 4));
    CHECK(spu.State().gpr[4].u32[0] == 0u, "SPU OutIntrMbox RCHCNT 0 after write");

    // MFC_RdListStallStat (25) / MFC_WrListStallAck (26)
    spu.State().mfc_list_stall_stat = 0b101u;
    run_one(enc_ch(0x00Du, MFC_RdListStallStat, 5));
    CHECK(spu.State().gpr[5].u32[0] == 0b101u, "MFC RdListStallStat reads stall bits");
    spu.State().gpr[1].u32[0] = 0b001u;
    run_one(enc_ch(0x10Du, MFC_WrListStallAck, 1));
    CHECK(spu.State().mfc_list_stall_stat == 0b100u, "MFC WrListStallAck clears acknowledged bit");
}

static void test_phase38_spu_double_fp_fpscr() {
    auto enc_rr = [](uint32_t op11, uint32_t rb, uint32_t ra, uint32_t rt) -> uint32_t {
        return (op11 << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    SpuInterpreter spu;
    auto run_one = [&](uint32_t insn, uint32_t pc = 0x100u) {
        spu.WriteLsBe32(pc, insn);
        spu.State().pc = pc;
        spu.State().npc = pc + 4u;
        spu.Step();
    };

    // DFA, DFS, DFM
    spu.State().gpr[1].f64[0] = 3.5;
    spu.State().gpr[1].f64[1] = -2.0;
    spu.State().gpr[2].f64[0] = 1.25;
    spu.State().gpr[2].f64[1] = 4.0;
    run_one(enc_rr(0x2CCu, 2, 1, 3));
    CHECK(spu.State().gpr[3].f64[0] == 4.75 && spu.State().gpr[3].f64[1] == 2.0, "SPU DFA");
    run_one(enc_rr(0x2CDu, 2, 1, 3));
    CHECK(spu.State().gpr[3].f64[0] == 2.25 && spu.State().gpr[3].f64[1] == -6.0, "SPU DFS");
    run_one(enc_rr(0x2CEu, 2, 1, 3));
    CHECK(spu.State().gpr[3].f64[0] == 4.375 && spu.State().gpr[3].f64[1] == -8.0, "SPU DFM");

    // DFMA, DFMS, DFNMS, DFNMA
    spu.State().gpr[4].f64[0] = 1.0;
    spu.State().gpr[4].f64[1] = 2.0;
    run_one(enc_rr(0x35Cu, 2, 1, 4));
    CHECK(spu.State().gpr[4].f64[0] == 5.375 && spu.State().gpr[4].f64[1] == -6.0, "SPU DFMA");

    spu.State().gpr[4].f64[0] = 1.0;
    spu.State().gpr[4].f64[1] = 2.0;
    run_one(enc_rr(0x35Du, 2, 1, 4));
    CHECK(spu.State().gpr[4].f64[0] == 3.375 && spu.State().gpr[4].f64[1] == -10.0, "SPU DFMS");

    spu.State().gpr[4].f64[0] = 1.0;
    spu.State().gpr[4].f64[1] = 2.0;
    run_one(enc_rr(0x35Eu, 2, 1, 4));
    CHECK(spu.State().gpr[4].f64[0] == -3.375 && spu.State().gpr[4].f64[1] == 10.0, "SPU DFNMS");

    spu.State().gpr[4].f64[0] = 1.0;
    spu.State().gpr[4].f64[1] = 2.0;
    run_one(enc_rr(0x35Fu, 2, 1, 4));
    CHECK(spu.State().gpr[4].f64[0] == -5.375 && spu.State().gpr[4].f64[1] == 6.0, "SPU DFNMA");

    // DFCGT, DFCMGT, DFCEQ, DFCMEQ (with negative & NaN)
    spu.State().gpr[5].f64[0] = -5.0;
    spu.State().gpr[6].f64[0] = 5.0;
    spu.State().gpr[5].f64[1] = std::numeric_limits<double>::quiet_NaN();
    spu.State().gpr[6].f64[1] = 1.0;
    run_one(enc_rr(0x2C3u, 6, 5, 7));
    CHECK(spu.State().gpr[7].u64[0] == 0ull && spu.State().gpr[7].u64[1] == 0ull, "SPU DFCGT");
    run_one(enc_rr(0x3CBu, 6, 5, 7));
    CHECK(spu.State().gpr[7].u64[0] == 0xFFFFFFFFFFFFFFFFull && spu.State().gpr[7].u64[1] == 0ull, "SPU DFCMEQ");
    run_one(enc_rr(0x2CBu, 6, 5, 7));
    CHECK(spu.State().gpr[7].u64[0] == 0ull && spu.State().gpr[7].u64[1] == 0ull, "SPU DFCMGT");
    run_one(enc_rr(0x3C3u, 6, 5, 7));
    CHECK(spu.State().gpr[7].u64[0] == 0ull && spu.State().gpr[7].u64[1] == 0ull, "SPU DFCEQ");

    // DFTSV (NaN=0x40, +Inf=0x20, -0.0=0x04)
    spu.State().gpr[8].f64[0] = std::numeric_limits<double>::quiet_NaN();
    spu.State().gpr[8].f64[1] = std::numeric_limits<double>::infinity();
    run_one(enc_rr(0x3BFu, 0x40u, 8, 9));
    CHECK(spu.State().gpr[9].u64[0] == 0xFFFFFFFFFFFFFFFFull && spu.State().gpr[9].u64[1] == 0ull, "SPU DFTSV NaN");
    run_one(enc_rr(0x3BFu, 0x20u, 8, 9));
    CHECK(spu.State().gpr[9].u64[0] == 0ull && spu.State().gpr[9].u64[1] == 0xFFFFFFFFFFFFFFFFull, "SPU DFTSV +Inf");

    // FSCRWR / FSCRRD
    spu.State().gpr[10].u32[0] = 0x000000A5u;
    spu.State().gpr[10].u32[1] = 0x0000005Au;
    run_one(enc_rr(0x3BAu, 0, 10, 0));
    run_one(enc_rr(0x398u, 0, 0, 11));
    CHECK(spu.State().gpr[11].u32[0] == 0x000000A5u && spu.State().gpr[11].u32[1] == 0x0000005Au,
          "SPU FSCRWR/FSCRRD round-trip");
}

static void test_phase39_ppu_thread_sync_expansion() {
    std::vector<uint8_t> mem(0x40000, 0);
    PpuState ppu{};
    Lv2Bridge lv2;
    Lv2Bridge::SetCurrentThreadId(100);

    // Recursive mutex create (attr flags at +4 = 0x10)
    write_be32(mem.data() + 0x1004, 0x10u);
    ppu.gpr[3] = 0x1010;
    ppu.gpr[4] = 0x1000;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 100) == 0,
          "P39 SYS_MUTEX_CREATE recursive");
    const uint32_t mtx_id = read_be32(mem.data() + 0x1010);

    ppu.gpr[3] = mtx_id;
    ppu.gpr[4] = 0;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 102) == 0,
          "P39 recursive mutex lock #1");
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 102) == 0,
          "P39 recursive mutex lock #2 (same thread)");
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 103) == 0,
          "P39 recursive mutex trylock #3");

    // Different thread unlock -> CELL_EPERM (0x80010009)
    Lv2Bridge::SetCurrentThreadId(200);
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 104) ==
          static_cast<int64_t>(0x80010009LL),
          "P39 mutex unlock by non-owner returns CELL_EPERM");
    Lv2Bridge::SetCurrentThreadId(100);
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 104) == 0, "P39 unlock #1");
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 104) == 0, "P39 unlock #2");
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 104) == 0, "P39 unlock #3");

    // Semaphore get_value (114)
    ppu.gpr[3] = 0x1020;
    ppu.gpr[4] = 0;
    ppu.gpr[5] = 3; // init
    ppu.gpr[6] = 5; // max
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 90) == 0,
          "P39 SYS_SEMAPHORE_CREATE");
    const uint32_t sem_id = read_be32(mem.data() + 0x1020);
    ppu.gpr[3] = sem_id;
    ppu.gpr[4] = 0x1024;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 114) == 0 &&
          read_be32(mem.data() + 0x1024) == 3u,
          "P39 SYS_SEMAPHORE_GET_VALUE == 3");

    // SYS_PPU_THREAD_GET_STACK_INFORMATION (49)
    ppu.gpr[3] = 0x1030;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 49) == 0 &&
          read_be32(mem.data() + 0x1034) == 0x00010000u,
          "P39 SYS_PPU_THREAD_GET_STACK_INFORMATION");

    // SYS_COND_SIGNAL_TO (110)
    ppu.gpr[3] = 0x1040;
    ppu.gpr[4] = mtx_id;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 105) == 0,
          "P39 SYS_COND_CREATE");
    const uint32_t cond_id = read_be32(mem.data() + 0x1040);
    ppu.gpr[3] = cond_id;
    ppu.gpr[4] = 100;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 110) == 0,
          "P39 SYS_COND_SIGNAL_TO");
}

static void test_phase40_lv2_syscall_expansion() {
    std::vector<uint8_t> mem(0x40000, 0);
    PpuState ppu{};
    Lv2Bridge lv2;

    // GETPPID (18)
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 18) == 0,
          "P40 SYS_PROCESS_GETPPID == 0");

    // IS_SPU_LOCK_LINE_RESERVATION_ADDRESS (14)
    ppu.gpr[3] = 0x2000;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 14) == 0,
          "P40 valid reservation address");
    ppu.gpr[3] = 0xFFFFFFFF;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 14) ==
          static_cast<int64_t>(0x8001000DLL),
          "P40 invalid reservation address returns CELL_EFAULT");

    // TIME_GET_TIMEZONE (146)
    ppu.gpr[3] = 0x1100;
    ppu.gpr[4] = 0x1104;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 146) == 0 &&
          read_be32(mem.data() + 0x1100) == 0u,
          "P40 SYS_TIME_GET_TIMEZONE returns UTC");

    // FS_RENAME (813) + FS_TRUNCATE (831) + FS_FTRUNCATE (832)
    lv2.MountFile("/dev_hdd0/a.bin", {'A', 'B', 'C', 'D'});
    std::memcpy(mem.data() + 0x1200, "/dev_hdd0/a.bin\0", 16);
    std::memcpy(mem.data() + 0x1240, "/dev_hdd0/b.bin\0", 16);
    ppu.gpr[3] = 0x1200;
    ppu.gpr[4] = 0x1240;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 813) == 0 &&
          !lv2.HasMountedFile("/dev_hdd0/a.bin") && lv2.HasMountedFile("/dev_hdd0/b.bin"),
          "P40 SYS_FS_RENAME moves file in VFS");

    ppu.gpr[3] = 0x1240;
    ppu.gpr[4] = 2;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 831) == 0,
          "P40 SYS_FS_TRUNCATE resizes file");
    ppu.gpr[3] = 0x1240;
    ppu.gpr[4] = 0x1300;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 808) == 0 &&
          read_be64(mem.data() + 0x1300 + 40) == 2ULL,
          "P40 truncated file size == 2");

    ppu.gpr[3] = 9999; // invalid fd
    ppu.gpr[4] = 10;
    CHECK(lv2.HandleSyscall(ppu, mem.data(), static_cast<uint32_t>(mem.size()), 832) ==
          static_cast<int64_t>(0x8001002ALL),
          "P40 SYS_FS_FTRUNCATE bad fd returns CELL_EBADF");
}

static void test_phase41_prx_reloc_expansion() {
    // Build minimal ET_DYN EM_PPC64 ELF64 with .text (16 bytes) and .rela.text (NONE, REL64, HIGHER, HIGHEST)
    std::vector<uint8_t> elf(64 + 64 * 3 + 16 + 24 * 4, 0);
    // ELF header
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2; elf[5] = 2; elf[6] = 1; // ELF64 BE v1
    write_be16(elf.data() + 16, 3u);   // ET_DYN
    write_be16(elf.data() + 18, 21u);  // EM_PPC64
    write_be32(elf.data() + 20, 1u);
    write_be64(elf.data() + 40, 64u);  // e_shoff
    write_be16(elf.data() + 58, 64u);  // e_shentsize
    write_be16(elf.data() + 60, 3u);   // e_shnum

    const uint64_t text_off = 64 + 64 * 3;
    const uint64_t rela_off = text_off + 16;
    // SH 1: .text (SHT_PROGBITS=1, SHF_ALLOC=2)
    write_be32(elf.data() + 64 + 64 * 1 + 4, 1u);
    write_be64(elf.data() + 64 + 64 * 1 + 8, 2u);
    write_be64(elf.data() + 64 + 64 * 1 + 16, 0u);
    write_be64(elf.data() + 64 + 64 * 1 + 24, text_off);
    write_be64(elf.data() + 64 + 64 * 1 + 32, 16u);
    // SH 2: .rela.text (SHT_RELA=4, sh_info=1)
    write_be32(elf.data() + 64 + 64 * 2 + 4, 4u);
    write_be64(elf.data() + 64 + 64 * 2 + 24, rela_off);
    write_be64(elf.data() + 64 + 64 * 2 + 32, 24u * 4u);
    write_be32(elf.data() + 64 + 64 * 2 + 44, 1u); // sh_info = .text
    write_be64(elf.data() + 64 + 64 * 2 + 56, 24u);

    auto write_rela = [&](size_t idx, uint64_t r_off, uint32_t r_type, int64_t r_addend) {
        uint8_t* p = elf.data() + rela_off + idx * 24;
        write_be64(p + 0, r_off);
        write_be64(p + 8, static_cast<uint64_t>(r_type));
        write_be64(p + 16, static_cast<uint64_t>(r_addend));
    };
    write_rela(0, 0, 0u, 0);                  // R_PPC64_NONE
    write_rela(1, 0, 44u, 0x100);             // R_PPC64_REL64 -> (load_base + 0x100) - (load_base + 0) = 0x100
    write_rela(2, 8, 39u, 0x0002000300000000LL); // R_PPC64_ADDR16_HIGHER -> 0x0003
    write_rela(3, 10, 41u, 0x0002000300000000LL); // R_PPC64_ADDR16_HIGHEST -> 0x0002

    std::vector<uint8_t> mem(0x40000, 0);
    PrxLoader loader;
    auto res = loader.LoadModule(mem.data(), static_cast<uint32_t>(mem.size()), 0x10000u,
                                 elf.data(), elf.size(), "reloc_test.prx");
    CHECK(res.success, "P41 PRX loads with expanded relocations");
    CHECK(res.module.relocs.applied == 4u && res.module.relocs.unsupported == 0u,
          "P41 all 4 relocations applied with 0 unsupported");
    CHECK(read_be64(mem.data() + 0x10000u) == 0x100ULL, "P41 R_PPC64_REL64 patched");
    CHECK(read_be16(mem.data() + 0x10008u) == 0x0003u, "P41 R_PPC64_ADDR16_HIGHER patched");
    CHECK(read_be16(mem.data() + 0x1000Au) == 0x0002u, "P41 R_PPC64_ADDR16_HIGHEST patched");
}

static void test_phase42_hle_core_modules() {
    HleModuleRegistry hle;
    hle.RegisterCoreModules();
    CHECK(hle.RegisteredCount() >= 9u, "P42 core HLE modules registered (>=9 NIDs)");
    CHECK(hle.FindSymbolName("cellSysmodule", 0x32267A31u) == "cellSysmoduleLoadModule",
          "P42 cellSysmoduleLoadModule NID symbol lookup");

    bool resolved = false;
    // IsLoaded before LoadModule -> CELL_SYSMODULE_ERROR_UNLOADED (0x80012001)
    CHECK(hle.Invoke("cellSysmodule", 0x5A59E258u, 0x10u, 0, 0, 0, resolved) ==
          static_cast<int64_t>(0x80012001LL) && resolved,
          "P42 cellSysmoduleIsLoaded returns UNLOADED initially");
    CHECK(hle.Invoke("cellSysmodule", 0x32267A31u, 0x10u, 0, 0, 0, resolved) == 0 && resolved,
          "P42 cellSysmoduleLoadModule(0x10)");
    CHECK(hle.Invoke("cellSysmodule", 0x5A59E258u, 0x10u, 0, 0, 0, resolved) == 0 && resolved,
          "P42 cellSysmoduleIsLoaded returns 0 after LoadModule");
    CHECK(hle.Invoke("cellSysmodule", 0x112A5EE9u, 0x10u, 0, 0, 0, resolved) == 0 && resolved,
          "P42 cellSysmoduleUnloadModule(0x10)");
    CHECK(hle.Invoke("cellSysmodule", 0x5A59E258u, 0x10u, 0, 0, 0, resolved) ==
          static_cast<int64_t>(0x80012001LL) && resolved,
          "P42 cellSysmoduleIsLoaded returns UNLOADED after UnloadModule");
    CHECK(hle.Invoke("cellSysutil", 0x189A74DAu, 0, 0, 0, 0, resolved) == 0 && resolved,
          "P42 cellSysutilCheckCallback");
    CHECK(hle.Invoke("sysPrxForUser", 0x350D454Eu, 0, 0, 0, 0, resolved) == 0 && resolved,
          "P42 sysPrxForUser::sys_ppu_thread_get_id");
    // Unresolved NID logs properly
    CHECK(hle.Invoke("cellFakeMod", 0xDEADBEEFu, 0, 0, 0, 0, resolved) ==
          static_cast<int64_t>(0x80010003LL) && !resolved && !hle.UnresolvedLog().empty(),
          "P42 unresolved NID returns CELL_ENOSYS and logs");
}

static void test_phase43_rsx_nv4097_expansion() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    std::vector<RsxDrawCall> draws;
    cp.SetDrawCallback([&](const RsxDrawCall& dc) { draws.push_back(dc); });

    cp.ProcessMethod(NV4097_SET_CULL_FACE_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_CULL_FACE, 0x0404u); // GL_FRONT
    cp.ProcessMethod(NV4097_SET_FRONT_FACE, 0x0900u); // GL_CW
    cp.ProcessMethod(NV4097_SET_COLOR_MASK, 0x00010101u);
    cp.ProcessMethod(NV4097_SET_ALPHA_TEST_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_VIEWPORT_HORIZONTAL, (640u << 16) | 10u);
    cp.ProcessMethod(NV4097_SET_VIEWPORT_VERTICAL, (480u << 16) | 20u);
    cp.ProcessMethod(NV4097_SET_BEGIN_END, static_cast<uint32_t>(RsxPrimitive::TriangleStrip));
    cp.ProcessMethod(NV4097_DRAW_ARRAYS, (3u << 24) | 0u); // count=4, first=0

    CHECK(draws.size() == 1u && cp.UnhandledMethods().empty(),
          "P43 NV4097 rasterizer commands handled cleanly");
    CHECK(draws[0].cull_face_enable && draws[0].cull_face == 0x0404u && draws[0].front_face == 0x0900u,
          "P43 cull/front-face propagated to RsxDrawCall");
    CHECK(draws[0].color_mask == 0x00010101u && draws[0].alpha_test_enable &&
          draws[0].primitive == RsxPrimitive::TriangleStrip && draws[0].count == 4u,
          "P43 color_mask/alpha_test/primitive/count propagated");
    CHECK(draws[0].viewport.x == 10u && draws[0].viewport.y == 20u &&
          draws[0].viewport.width == 640u && draws[0].viewport.height == 480u,
          "P43 viewport propagated");
}

static void test_phase44_webgpu_pipeline_key() {
    using namespace rpcs3_wasm::rsx;
    RsxDrawCall dc;
    dc.vp_hash = 0x1111u;
    dc.fp_hash = 0x2222u;
    dc.primitive = RsxPrimitive::Triangles;
    const uint64_t h_base = PipelineKey::FromDrawCall(dc, static_cast<uint32_t>(RsxSurfaceColorFormat::A8R8G8B8)).ComputeHash();
    CHECK(h_base == PipelineKey::FromDrawCall(dc, static_cast<uint32_t>(RsxSurfaceColorFormat::A8R8G8B8)).ComputeHash(),
          "P44 PipelineKey hash deterministic");

    dc.cull_face_enable = true;
    const uint64_t h_cull = PipelineKey::FromDrawCall(dc, static_cast<uint32_t>(RsxSurfaceColorFormat::A8R8G8B8)).ComputeHash();
    CHECK(h_cull != h_base, "P44 PipelineKey differentiates cull_face_enable");

    dc.front_face = 0x0900u;
    const uint64_t h_ff = PipelineKey::FromDrawCall(dc, static_cast<uint32_t>(RsxSurfaceColorFormat::A8R8G8B8)).ComputeHash();
    CHECK(h_ff != h_cull, "P44 PipelineKey differentiates front_face");

    dc.alpha_test_enable = true;
    CHECK(PipelineKey::FromDrawCall(dc, static_cast<uint32_t>(RsxSurfaceColorFormat::A8R8G8B8)).ComputeHash() != h_ff,
          "P44 PipelineKey differentiates alpha_test_enable");

    RsxPipelineCache cache;
    PipelineCacheEntry e{};
    e.key_hash = h_base;
    e.vertex_wgsl = "@vertex fn main() -> @builtin(position) vec4<f32> { return vec4(0.0); }";
    e.fragment_wgsl = "@fragment fn main() -> @location(0) vec4<f32> { return vec4(1.0); }";
    e.last_used_frame = 1;
    CHECK(cache.Insert(e) && cache.Lookup(h_base, 2) != nullptr && cache.Hits() == 1u,
          "P44 RsxPipelineCache stores and hits FromDrawCall key");
}

static void test_phase45_shader_translator_ops() {
    using namespace rpcs3_wasm::rsx;
    RsxShaderTranslator tr;
    auto mk = [](RsxShaderOp op, uint32_t num_src, bool dst_out = false, uint32_t dst = 0) {
        RsxShaderInsn i{};
        i.op = op;
        i.num_src = num_src;
        i.dst_is_output = dst_out;
        i.dst_index = dst;
        for (uint32_t s = 0; s < num_src; ++s) {
            i.src[s].type = RsxSrcRegType::Temp;
            i.src[s].index = s;
        }
        return i;
    };
    std::vector<RsxShaderInsn> ir = {
        mk(RsxShaderOp::SEQ, 2, false, 0),
        mk(RsxShaderOp::SGT, 2, false, 1),
        mk(RsxShaderOp::SLE, 2, false, 2),
        mk(RsxShaderOp::LRP, 3, false, 3),
        mk(RsxShaderOp::POW, 2, true, 0),
    };
    auto r1 = tr.TranslateIR(RsxShaderStage::Fragment, ir);
    CHECK(r1.success && r1.errors.empty(), "P45 Cg->WGSL translation succeeds");
    CHECK(r1.wgsl.find("==") != std::string::npos && r1.wgsl.find("mix(") != std::string::npos &&
          r1.wgsl.find("pow(max(") != std::string::npos,
          "P45 WGSL contains SEQ/LRP/POW emissions");
    auto r2 = tr.TranslateIR(RsxShaderStage::Fragment, ir);
    CHECK(r2.success && r2.program_hash == r1.program_hash, "P45 shader translation cache hit");
}

static void test_phase46_input_bridge_expansion() {
    InputBridge input;
    CHECK(input.ConnectedCount() == 0u, "P46 initially 0 connected pads");

    PadState p0{};
    p0.connected = true;
    p0.rumble_supported = true;
    p0.buttons = 0x0003u;
    input.UpdatePad(0, p0);
    CHECK(input.ConnectedCount() == 1u && input.GetPressedEdges(0) == 0x0003u,
          "P46 pad 0 connected with pressed edges 0x0003");

    p0.buttons = 0x0006u;
    input.UpdatePad(0, p0);
    CHECK(input.GetPressedEdges(0) == 0x0004u && input.GetReleasedEdges(0) == 0x0001u,
          "P46 button edge press/release detection");

    input.SetRumble(0, 128u, 255u);
    CHECK(input.GetRumbleSmall(0) == 128u && input.GetRumbleLarge(0) == 255u,
          "P46 rumble motor state set/get");

    input.DisconnectAll();
    CHECK(input.ConnectedCount() == 0u && input.GetRumbleLarge(0) == 0u,
          "P46 DisconnectAll resets pads and rumble");
}

static void test_phase47_browser_stability_budget() {
    auto& mb = MemoryBudget::Instance();
    mb.Reset();
    CHECK(mb.GetRemainingBytes() == kMemoryLimitBytes, "P47 remaining budget equals 2.3GB after reset");
    CHECK(mb.IsWithinBudget(1024ULL * 1024ULL), "P47 1 MiB fits within budget");
    CHECK(!mb.IsWithinBudget(kMemoryLimitBytes + 1ULL), "P47 >2.3GB rejected cleanly");
    CHECK(mb.TryReserve(MemoryCategory::WasmLinear, 64ULL * 1024ULL * 1024ULL),
          "P47 reserve 64 MiB succeeds");
    CHECK(mb.GetRemainingBytes() == kMemoryLimitBytes - 64ULL * 1024ULL * 1024ULL,
          "P47 remaining bytes updated accurately");
    mb.Release(MemoryCategory::WasmLinear, 64ULL * 1024ULL * 1024ULL);
    CHECK(mb.GetRemainingBytes() == kMemoryLimitBytes, "P47 release restores budget");
}

static void test_phase48_multi_elf_integration() {
    // Build a minimal big-endian EM_PPC64 ET_EXEC ELF64 (entry = 0x10000)
    const uint32_t entry = 0x10000u;
    const uint32_t code_off = 0x100u;
    const uint32_t str_off = 0x140u;
    const char msg[] = "P48 MULTI-ELF OK\n";
    std::vector<uint8_t> elf(0x180, 0);
    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2; elf[5] = 2; elf[6] = 1;
    write_be16(elf.data() + 16, 2u);     // ET_EXEC
    write_be16(elf.data() + 18, 21u);    // EM_PPC64
    write_be32(elf.data() + 20, 1u);
    write_be64(elf.data() + 24, entry);  // e_entry
    write_be64(elf.data() + 32, 64u);    // e_phoff
    write_be16(elf.data() + 54, 56u);    // e_phentsize
    write_be16(elf.data() + 56, 1u);     // e_phnum

    // PT_LOAD segment mapping file [0x100..0x180) -> VA [0x10000..0x10080)
    write_be32(elf.data() + 64 + 0, 1u);       // PT_LOAD
    write_be32(elf.data() + 64 + 4, 5u);       // PF_R | PF_X
    write_be64(elf.data() + 64 + 8, code_off);
    write_be64(elf.data() + 64 + 16, entry);
    write_be64(elf.data() + 64 + 24, entry);
    write_be64(elf.data() + 64 + 32, 0x80u);
    write_be64(elf.data() + 64 + 40, 0x80u);

    auto enc_li = [](uint32_t rd, int16_t imm) -> uint32_t {
        return (14u << 26) | (rd << 21) | (0u << 16) | static_cast<uint16_t>(imm);
    };
    auto enc_oris = [](uint32_t rs, uint32_t ra, uint16_t imm) -> uint32_t {
        return (25u << 26) | (rs << 21) | (ra << 16) | imm;
    };
    auto enc_ori = [](uint32_t rs, uint32_t ra, uint16_t imm) -> uint32_t {
        return (24u << 26) | (rs << 21) | (ra << 16) | imm;
    };
    constexpr uint32_t SC = 0x44000002u;

    uint32_t pc = code_off;
    auto emit = [&](uint32_t insn) { write_be32(elf.data() + pc, insn); pc += 4; };
    // GETPID (1)
    emit(enc_li(11, 1));
    emit(SC);
    // GETPPID (18)
    emit(enc_li(11, 18));
    emit(SC);
    // TTY_WRITE(0, 0x10040, len, 0x10070)
    emit(enc_li(3, 0));
    emit(enc_oris(0, 4, 0x0001u));
    emit(enc_ori(4, 4, 0x0040u));
    emit(enc_li(5, static_cast<int16_t>(sizeof(msg) - 1)));
    emit(enc_oris(0, 6, 0x0001u));
    emit(enc_ori(6, 6, 0x0070u));
    emit(enc_li(11, 403));
    emit(SC);
    // SYS_PROCESS_EXIT(0)
    emit(enc_li(3, 0));
    emit(enc_li(11, 3));
    emit(SC);

    std::memcpy(elf.data() + str_off, msg, sizeof(msg) - 1);

    PpuInterpreter ppu;
    Lv2Bridge lv2;
    std::string tty;
    lv2.SetTtyCallback([&](const std::string& s) { tty += s; });
    CHECK(ppu.AllocateMemory(0x40000u), "P48 allocate PPU memory");
    ppu.SetSyscallHandler([&](PpuState& st, uint64_t num) {
        return lv2.HandleSyscall(st, ppu.MemoryData(), static_cast<uint32_t>(ppu.MemorySize()), num);
    });

    auto load = Elf64Loader::LoadIntoPpu(ppu, elf.data(), elf.size());
    CHECK(load.success, "P48 ELF64 loads cleanly");
    const uint64_t steps = ppu.Run(64);
    CHECK(steps >= 10 && lv2.ProcessExited() && lv2.ExitCode() == 0,
          "P48 ELF64 executes GETPID+GETPPID+TTY_WRITE+EXIT cleanly");
    CHECK(tty == msg, "P48 ELF64 TTY output matches exactly");
    CHECK(lv2.SyscallCount() == 4u, "P48 ELF64 issued all 4 syscalls");
}

static void test_phase49_perf_and_cache_tuning() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    for (int i = 0; i < 10000; ++i) {
        cp.ProcessMethod(NV4097_NO_OPERATION, 0u);
    }
    CHECK(cp.CommandsProcessed() == 10000u && cp.UnhandledMethods().empty(),
          "P49 RSX NOP fast path counts commands cleanly");

    RsxPipelineCache cache;
    for (uint64_t i = 0; i < RsxPipelineCache::kMaxEntries + 16; ++i) {
        PipelineCacheEntry e{};
        e.key_hash = 0x1000ULL + i;
        e.vertex_wgsl = "vs";
        e.fragment_wgsl = "fs";
        e.last_used_frame = i;
        cache.Insert(e);
    }
    CHECK(cache.Size() <= RsxPipelineCache::kMaxEntries,
          "P49 RsxPipelineCache enforces kMaxEntries LRU ceiling");
}

static void test_phase51_spu_op11_complete() {
    SpuInterpreter spu;
    spu.Reset();

    auto enc_rr = [](uint32_t op11, uint32_t rt, uint32_t ra, uint32_t rb = 0u) -> uint32_t {
        return ((op11 & 0x7ffu) << 21) | ((rb & 0x7fu) << 14) | ((ra & 0x7fu) << 7) | (rt & 0x7fu);
    };

    // MTSPR r3 -> SRR0 (SPR 0), then MFSPR SRR0 -> r4
    spu.State().gpr[3].u32[0] = 0x204u;
    spu.WriteLsBe32(0x000u, enc_rr(0x10cu, 3u, 0u)); // MTSPR
    spu.WriteLsBe32(0x004u, enc_rr(0x00cu, 4u, 0u)); // MFSPR
    CHECK(spu.Step() && spu.State().srr0 == 0x204u, "P51 SPU MTSPR sets SRR0");
    CHECK(spu.Step() && spu.State().gpr[4].u32[0] == 0x204u, "P51 SPU MFSPR reads SRR0");

    // IRET with E=1 (bit 18) jumps to SRR0 and enables interrupts
    spu.WriteLsBe32(0x008u, enc_rr(0x1aau, 0u, 0u) | (1u << 18)); // IRET E=1
    CHECK(spu.Step() && spu.State().pc == 0x204u && spu.State().interrupts_enabled,
          "P51 SPU IRET E=1 jumps to SRR0 and enables interrupts");

    // BISLED not taken when event_status == 0 (links PC+4, D=1 clears interrupts)
    spu.State().event_status = 0u;
    spu.State().gpr[5].u32[0] = 0x300u;
    spu.WriteLsBe32(0x204u, enc_rr(0x1abu, 6u, 5u) | (1u << 19)); // BISLED D=1
    CHECK(spu.Step() && spu.State().pc == 0x208u && spu.State().gpr[6].u32[0] == 0x208u && !spu.State().interrupts_enabled,
          "P51 SPU BISLED not taken when event_status==0");

    // BISLED taken when event_status != 0
    spu.State().event_status = 1u;
    spu.WriteLsBe32(0x208u, enc_rr(0x1abu, 7u, 5u) | (1u << 18)); // BISLED E=1
    CHECK(spu.Step() && spu.State().pc == 0x300u && spu.State().gpr[7].u32[0] == 0x20cu && spu.State().interrupts_enabled,
          "P51 SPU BISLED taken when event_status!=0");
}

static void test_phase52_ppu_context_switch() {
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();

    // Thread A state
    ppu.State().gpr[3] = 0x1122334455667788ULL;
    ppu.State().fpr[1] = 3.25;
    ppu.State().vr[2].u32[0] = 0xDEADBEEFu;
    ppu.State().lr = 0x1004ULL;
    ppu.State().ctr = 0x20ULL;
    ppu.State().cr = 0x40000000u;
    ppu.State().xer = 0x80000000u;
    ppu.State().cia = 0x1000u;
    ppu.State().nia = 0x1004u;
    ppu.State().reservation_valid = true;
    ppu.State().reservation_addr = 0x4000u;

    PpuState ctx_a{}, ctx_b{};
    ctx_b.gpr[3] = 0xCAFEBABE00000001ULL;
    ctx_b.fpr[1] = -7.5;
    ctx_b.vr[2].u32[0] = 0x12345678u;
    ctx_b.lr = 0x2008ULL;
    ctx_b.cia = 0x2000u;
    ctx_b.nia = 0x2004u;
    ctx_b.reservation_valid = true;
    ctx_b.reservation_addr = 0x8000u;

    ppu.SwitchContext(ctx_a, ctx_b);
    CHECK(ppu.ContextSwitches() == 1u, "P52 SwitchContext increments counter");
    CHECK(ppu.State().gpr[3] == 0xCAFEBABE00000001ULL && ppu.State().fpr[1] == -7.5 &&
              ppu.State().vr[2].u32[0] == 0x12345678u && ppu.State().cia == 0x2000u,
          "P52 SwitchContext loads Thread B state");
    CHECK(!ppu.State().reservation_valid, "P52 SwitchContext clears LL/SC reservation");

    ppu.State().gpr[3] = 0xCAFEBABE00000002ULL;
    ppu.SwitchContext(ctx_b, ctx_a);
    CHECK(ppu.ContextSwitches() == 2u, "P52 second SwitchContext increments counter");
    CHECK(ppu.State().gpr[3] == 0x1122334455667788ULL && ppu.State().fpr[1] == 3.25 &&
              ppu.State().vr[2].u32[0] == 0xDEADBEEFu && ppu.State().lr == 0x1004ULL &&
              ppu.State().cr == 0x40000000u && ppu.State().xer == 0x80000000u &&
              !ppu.State().reservation_valid,
          "P52 SwitchContext restores Thread A cleanly without stale reservation");
    CHECK(ctx_b.gpr[3] == 0xCAFEBABE00000002ULL, "P52 SwitchContext saves modified Thread B GPR");
}

static void test_phase53_spu_mfc_dma_expansion() {
    SpuInterpreter spu;
    spu.Reset();
    std::vector<uint8_t> mem(4096, 0);
    spu.AttachMainMemory(mem.data(), static_cast<uint32_t>(mem.size()));

    // Write pattern to main mem, pull via MFC_GETB, verify in LS
    mem[0x100] = 0xAAu; mem[0x101] = 0x55u; mem[0x102] = 0xDEu; mem[0x103] = 0xADu;
    MfcCommand getb{0x200u, 0x100u, 0u, 16u, 3u, MFC_GETB_CMD};
    CHECK(spu.ExecuteMfcDma(getb) && (spu.State().mfc_tag_status & (1u << 3u)) != 0u,
          "P53 MFC_GETB transfers and sets tag bit");
    CHECK(spu.LocalStore()[0x200] == 0xAAu && spu.LocalStore()[0x203] == 0xADu,
          "P53 MFC_GETB copies bytes into LS");

    // Push back via MFC_PUTRF to another main mem offset
    MfcCommand putrf{0x200u, 0x300u, 0u, 16u, 4u, MFC_PUTRF_CMD};
    CHECK(spu.ExecuteMfcDma(putrf) && mem[0x300] == 0xAAu && mem[0x303] == 0xADu,
          "P53 MFC_PUTRF copies LS back to main memory");

    // Barrier / EIEIO / SYNC succeed with size=0 and set tag status
    MfcCommand bar{0u, 0u, 0u, 0u, 5u, MFC_BARRIER_CMD};
    MfcCommand eie{0u, 0u, 0u, 0u, 6u, MFC_EIEIO_CMD};
    MfcCommand syn{0u, 0u, 0u, 0u, 7u, MFC_SYNC_CMD};
    CHECK(spu.ExecuteMfcDma(bar) && spu.ExecuteMfcDma(eie) && spu.ExecuteMfcDma(syn),
          "P53 MFC_BARRIER/EIEIO/SYNC succeed without touching memory");
    CHECK((spu.State().mfc_tag_status & ((1u << 5u) | (1u << 6u) | (1u << 7u))) ==
              ((1u << 5u) | (1u << 6u) | (1u << 7u)),
          "P53 MFC ordering commands set tag status bits");
}

static void test_phase54_lv2_virtual_memory() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(4u * 1024u * 1024u, 0);
    PpuState st{};
    auto rd32 = [&](uint32_t a) {
        return (uint32_t(mem[a]) << 24) | (uint32_t(mem[a+1]) << 16) | (uint32_t(mem[a+2]) << 8) | uint32_t(mem[a+3]);
    };

    // Container create / get size / destroy
    st.gpr[3] = 0x100u; st.gpr[4] = 0x100000u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 324) == 0, "P54 SYS_MEMORY_CONTAINER_CREATE ok");
    const uint32_t cid = rd32(0x100u);
    CHECK(cid != 0u, "P54 container id non-zero");

    st.gpr[3] = 0x110u; st.gpr[4] = cid;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 343) == 0 && rd32(0x110u) == 0x100000u,
          "P54 SYS_MEMORY_CONTAINER_GET_SIZE matches");

    st.gpr[3] = cid;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 325) == 0, "P54 SYS_MEMORY_CONTAINER_DESTROY ok");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 325) != 0, "P54 double destroy fails");

    // Mmapper allocate address (1 MiB aligned) + get page attribute
    st.gpr[3] = 0x20000u; st.gpr[6] = 0x120u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 330) == 0, "P54 SYS_MMAPPER_ALLOCATE_ADDRESS ok");
    const uint32_t mapped = rd32(0x120u);
    CHECK((mapped & 0xFFFFFu) == 0u && mapped != 0u, "P54 mmapper address is 1 MiB aligned");

    st.gpr[3] = mapped; st.gpr[4] = 0x140u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 351) == 0 && rd32(0x14Cu) == 0x10000u,
          "P54 SYS_MEMORY_GET_PAGE_ATTRIBUTE reports 64 KiB page");

    st.gpr[3] = 0xDEAD0000u; st.gpr[4] = 0x140u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 351) != 0,
          "P54 SYS_MEMORY_GET_PAGE_ATTRIBUTE rejects unmapped addr");
}

static void test_phase55_vfs_dirs_and_savedata() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState st{};
    auto put_str = [&](uint32_t a, const char* s) {
        std::memcpy(mem.data() + a, s, std::strlen(s) + 1);
    };
    auto rd32 = [&](uint32_t a) {
        return (uint32_t(mem[a]) << 24) | (uint32_t(mem[a+1]) << 16) | (uint32_t(mem[a+2]) << 8) | uint32_t(mem[a+3]);
    };

    const char* save_dir = "/dev_hdd0/home/00000001/savedata/TEST00001";
    const char* save_file = "/dev_hdd0/home/00000001/savedata/TEST00001/PARAM.SFO";
    put_str(0x100u, save_dir);
    put_str(0x200u, save_file);

    st.gpr[3] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 811) == 0, "P55 SYS_FS_MKDIR savedata dir");

    lv2.MountFile(save_file, {'\0', 'P', 'S', 'F'});

    st.gpr[3] = 0x100u; st.gpr[4] = 0x300u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 805) == 0, "P55 SYS_FS_OPENDIR ok");
    const uint32_t dfd = rd32(0x300u);

    st.gpr[3] = dfd; st.gpr[4] = 0x400u; st.gpr[5] = 0x500u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 806) == 0 && mem[0x507u] == 1u,
          "P55 SYS_FS_READDIR returns PARAM.SFO");
    CHECK(std::strcmp(reinterpret_cast<const char*>(mem.data() + 0x402u), "PARAM.SFO") == 0,
          "P55 SYS_FS_READDIR entry name matches");

    st.gpr[3] = dfd;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 807) == 0, "P55 SYS_FS_CLOSEDIR ok");

    st.gpr[3] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 812) == 0, "P55 SYS_FS_RMDIR ok");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 812) != 0, "P55 SYS_FS_RMDIR missing fails");
}

static void test_phase56_prx_symbol_resolution() {
    PrxLoader loader;
    std::vector<uint8_t> mem(0x40000u, 0);

    // Encrypted SPRX ("SCE\0") must still be explicitly rejected
    const uint8_t fake_self[16] = {'S', 'C', 'E', '\0', 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0};
    auto self_res = loader.LoadModule(mem.data(), uint32_t(mem.size()), 0x10000u, fake_self, sizeof(fake_self), "drm.sprx");
    CHECK(!self_res.success && self_res.is_encrypted_self, "P56 encrypted SPRX rejected explicitly");

    CHECK(loader.ListLoadedHandles().empty(), "P56 ListLoadedHandles empty initially");
    CHECK(loader.FindModuleByName("nonexistent.prx") == nullptr, "P56 FindModuleByName returns null when absent");
    CHECK(loader.ResolveAllImports(mem.data(), uint32_t(mem.size())) == 0u, "P56 ResolveAllImports returns 0 when empty");
    CHECK(loader.GetUnresolvedSymbols(999u).empty(), "P56 GetUnresolvedSymbols returns empty for invalid handle");
}

static void test_phase57_hle_library_expansion() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    CHECK(reg.HasFunction("cellGcmSys", 0x4AE8D215u) &&
              reg.FindSymbolName("cellGcmSys", 0x4AE8D215u) == "cellGcmSetFlipMode",
          "P57 cellGcmSetFlipMode NID registered");
    CHECK(reg.HasFunction("cellAudio", 0x0B168F92u) &&
              reg.FindSymbolName("cellAudio", 0x0B168F92u) == "cellAudioInit",
          "P57 cellAudioInit NID registered");
    CHECK(reg.HasFunction("cellPad", 0x1CF98800u) &&
              reg.FindSymbolName("cellPad", 0x1CF98800u) == "cellPadInit",
          "P57 cellPadInit NID registered");

    bool ok = false;
    CHECK(reg.Invoke("cellAudio", 0x0B168F92u, 0, 0, 0, 0, ok) == 0 && ok, "P57 invoke cellAudioInit");
    CHECK(reg.Invoke("cellPad", 0x1CF98800u, 1, 0, 0, 0, ok) == 0 && ok, "P57 invoke cellPadInit");
    CHECK(reg.Invoke("cellPad", 0xA703A51Du, 0, 0, 0, 0, ok) == 0 && ok, "P57 invoke cellPadGetInfo2");
    CHECK(reg.RegisteredCount() >= 20u, "P57 core HLE registry has >= 20 functions");
}

static void test_phase58_rsx_texture_depth_blend() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    RsxDrawCall captured{};
    cp.SetDrawCallback([&](const RsxDrawCall& dc) { captured = dc; });
    cp.ProcessMethod(NV4097_SET_DEPTH_TEST_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_DEPTH_FUNC, 0x0203u); // GL_LEQUAL
    cp.ProcessMethod(NV4097_SET_BLEND_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_BLEND_FUNC_SFACTOR, 0x0302u); // GL_SRC_ALPHA
    cp.ProcessMethod(NV4097_SET_BLEND_FUNC_DFACTOR, 0x0303u); // GL_ONE_MINUS_SRC_ALPHA
    cp.ProcessMethod(NV4097_SET_BLEND_EQUATION, 0x800Au);     // GL_FUNC_SUBTRACT
    cp.ProcessMethod(NV4097_SET_TEXTURE_OFFSET0, 0x00400000u);
    cp.ProcessMethod(NV4097_SET_TEXTURE_FORMAT0, 0x85u);
    cp.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u);

    CHECK(captured.depth_test && captured.depth_func == 0x0203u, "P58 RSX depth_func propagated");
    CHECK(captured.blend_enable && captured.blend_sfactor == 0x0302u &&
              captured.blend_dfactor == 0x0303u && captured.blend_equation == 0x800Au,
          "P58 RSX blend factors and equation propagated");
    CHECK(captured.texture0_offset == 0x00400000u && captured.texture0_format == 0x85u,
          "P58 RSX texture0 offset and format propagated");
}

static void test_phase59_webgpu_pipeline_integration() {
    using namespace rpcs3_wasm::rsx;
    RsxDrawCall a{};
    RsxDrawCall b{};
    b.depth_func = 0x0203u; // GL_LEQUAL
    RsxDrawCall c{};
    c.blend_enable = true;
    c.blend_sfactor = 0x0302u;
    c.blend_dfactor = 0x0303u;
    RsxDrawCall d{};
    d.texture0_format = 0x85u;

    const uint64_t ha = PipelineKey::FromDrawCall(a).ComputeHash();
    const uint64_t hb = PipelineKey::FromDrawCall(b).ComputeHash();
    const uint64_t hc = PipelineKey::FromDrawCall(c).ComputeHash();
    const uint64_t hd = PipelineKey::FromDrawCall(d).ComputeHash();

    CHECK(ha != hb && ha != hc && ha != hd && hb != hc && hc != hd,
          "P59 PipelineKey hashes distinguish depth_func, blend, and texture0_format");

    RsxPipelineCache cache;
    PipelineCacheEntry e{ha, "vs", "fs", 0, 1};
    CHECK(cache.Insert(e) && cache.Lookup(ha, 2) != nullptr && cache.Lookup(hb, 2) == nullptr,
          "P59 RsxPipelineCache hits exact key and misses divergent state");
}

static void test_phase60_multi_homebrew_integration() {
    auto build_ppc64_elf = [](const std::vector<uint32_t>& code, const std::string& msg) -> std::vector<uint8_t> {
        std::vector<uint8_t> elf(0x300, 0);
        auto w16 = [&](size_t o, uint16_t v) { elf[o] = v >> 8; elf[o+1] = v & 0xFF; };
        auto w32 = [&](size_t o, uint32_t v) { elf[o] = v >> 24; elf[o+1] = (v >> 16) & 0xFF; elf[o+2] = (v >> 8) & 0xFF; elf[o+3] = v & 0xFF; };
        auto w64 = [&](size_t o, uint64_t v) { w32(o, uint32_t(v >> 32)); w32(o + 4, uint32_t(v)); };
        elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 2; elf[6] = 1; // ELF64, BE, v1
        w16(16, 2);   // ET_EXEC
        w16(18, 21);  // EM_PPC64
        w32(20, 1);
        w64(24, 0x10000ULL); // e_entry
        w64(32, 64ULL);      // e_phoff
        w16(52, 64); w16(54, 56); w16(56, 1);
        // PT_LOAD
        w32(64, 1); w32(68, 7);
        w64(72, 0x100ULL); w64(80, 0x10000ULL); w64(88, 0x10000ULL);
        w64(96, 0x200ULL); w64(104, 0x200ULL); w64(112, 0x1000ULL);
        for (size_t i = 0; i < code.size(); ++i) w32(0x100 + i * 4, code[i]);
        std::memcpy(elf.data() + 0x200, msg.data(), std::min<size_t>(msg.size(), 63));
        return elf;
    };
    auto li = [](uint32_t rt, int16_t imm) -> uint32_t { return (14u << 26) | (rt << 21) | (uint16_t(imm)); };
    auto lis = [](uint32_t rt, int16_t imm) -> uint32_t { return (15u << 26) | (rt << 21) | (uint16_t(imm)); };
    auto ori = [](uint32_t ra, uint32_t rs, uint16_t imm) -> uint32_t { return (24u << 26) | (rs << 21) | (ra << 16) | imm; };
    constexpr uint32_t SC = 0x44000002u;

    // Title A: HelloTTY (GETPID -> TTY_WRITE("TITLE_A\n") -> EXIT(0))
    {
        PpuInterpreter ppu(0x40000u);
        Lv2Bridge lv2;
        std::string tty;
        lv2.SetTtyCallback([&](const std::string& s) { tty += s; });
        ppu.SetSyscallHandler([&](PpuState& s, uint64_t num) { return lv2.HandleSyscall(s, ppu.MemoryData(), ppu.MemorySize(), num); });
        auto elf = build_ppc64_elf({
            li(11, 1), SC,
            li(3, 1), lis(4, 1), ori(4, 4, 0x0100), li(5, 8), li(6, 0x0200), li(11, 403), SC,
            li(3, 0), li(11, 3), SC
        }, "TITLE_A\n");
        auto load = Elf64Loader::LoadIntoPpu(ppu, elf.data(), elf.size());
        CHECK(load.success, "P60 Title A ELF64 loaded");
        ppu.Run(32);
        CHECK(lv2.ProcessExited() && lv2.ExitCode() == 0 && tty == "TITLE_A\n",
              "P60 Title A ran GETPID+TTY_WRITE+EXIT(0)");
    }

    // Title B: MemVfsApp (CONTAINER_CREATE -> FS_MKDIR -> EXIT(7))
    {
        PpuInterpreter ppu(0x40000u);
        Lv2Bridge lv2;
        ppu.SetSyscallHandler([&](PpuState& s, uint64_t num) { return lv2.HandleSyscall(s, ppu.MemoryData(), ppu.MemorySize(), num); });
        auto elf = build_ppc64_elf({
            lis(3, 1), ori(3, 3, 0x0180), lis(4, 1), ori(4, 4, 0x0000), li(11, 324), SC,
            lis(3, 1), ori(3, 3, 0x0100), li(11, 811), SC,
            li(3, 7), li(11, 3), SC
        }, "/dev_hdd0/game/HB002");
        auto load = Elf64Loader::LoadIntoPpu(ppu, elf.data(), elf.size());
        CHECK(load.success, "P60 Title B ELF64 loaded");
        ppu.Run(32);
        CHECK(lv2.ProcessExited() && lv2.ExitCode() == 7,
              "P60 Title B ran CONTAINER_CREATE+FS_MKDIR+EXIT(7)");
    }

    // Title C: RsxSpuApp (GETPPID -> TTY_WRITE("TITLE_C\n") -> EXIT(0)) + SPU MFC + RSX draw
    {
        PpuInterpreter ppu(0x40000u);
        Lv2Bridge lv2;
        std::string tty;
        lv2.SetTtyCallback([&](const std::string& s) { tty += s; });
        ppu.SetSyscallHandler([&](PpuState& s, uint64_t num) { return lv2.HandleSyscall(s, ppu.MemoryData(), ppu.MemorySize(), num); });
        auto elf = build_ppc64_elf({
            li(11, 18), SC,
            li(3, 1), lis(4, 1), ori(4, 4, 0x0100), li(5, 8), li(6, 0x0200), li(11, 403), SC,
            li(3, 0), li(11, 3), SC
        }, "TITLE_C\n");
        auto load = Elf64Loader::LoadIntoPpu(ppu, elf.data(), elf.size());
        CHECK(load.success, "P60 Title C ELF64 loaded");
        ppu.Run(32);
        CHECK(lv2.ProcessExited() && lv2.ExitCode() == 0 && tty == "TITLE_C\n",
              "P60 Title C ran GETPPID+TTY_WRITE+EXIT(0)");

        SpuInterpreter spu;
        spu.AttachMainMemory(ppu.MemoryData(), ppu.MemorySize());
        MfcCommand bar{0, 0, 0, 0, 1, MFC_BARRIER_CMD};
        CHECK(spu.ExecuteMfcDma(bar), "P60 Title C SPU MFC_BARRIER ok");

        using namespace rpcs3_wasm::rsx;
        RsxCommandProcessor cp;
        RsxDrawCall dc{};
        cp.SetDrawCallback([&](const RsxDrawCall& d) { dc = d; });
        cp.ProcessMethod(NV4097_SET_DEPTH_FUNC, 0x0203u);
        cp.ProcessMethod(NV4097_SET_TEXTURE_FORMAT0, 0x85u);
        cp.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u);
        CHECK(dc.depth_func == 0x0203u && PipelineKey::FromDrawCall(dc).ComputeHash() != 0ULL,
              "P60 Title C RSX draw + PipelineKey hash ok");
    }
}

static void test_phase61_spu_audit_and_ops() {
    SpuInterpreter spu;
    spu.Reset();
    auto enc_rrr = [](uint32_t op4, uint32_t rt, uint32_t ra, uint32_t rb, uint32_t rc) -> uint32_t {
        return (op4 << 28) | ((rt & 0x7Fu) << 21) | ((rb & 0x7Fu) << 14) | ((ra & 0x7Fu) << 7) | (rc & 0x7Fu);
    };
    auto enc_op10 = [](uint32_t op10, uint32_t rt, uint32_t ra, uint32_t i8) -> uint32_t {
        return (op10 << 22) | ((i8 & 0xFFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };

    // MPYA (op4=0xC): (-3) * 4 + 100 = 88
    spu.State().gpr[1].u32[0] = static_cast<uint32_t>(-3);
    spu.State().gpr[2].u32[0] = 4u;
    spu.State().gpr[3].u32[0] = 100u;
    spu.WriteLsBe32(0x000u, enc_rrr(0xCu, 4, 1, 2, 3));
    CHECK(spu.Step() && spu.State().gpr[4].u32[0] == 88u, "P61 SPU MPYA op4=0xC computes int16*int16+int32");

    // FMA (op4=0xE): 2.0 * 3.0 + 1.5 = 7.5, FMS (op4=0xF): 2.0 * 3.0 - 1.5 = 4.5
    spu.State().gpr[5].f32[0] = 2.0f;
    spu.State().gpr[6].f32[0] = 3.0f;
    spu.State().gpr[7].f32[0] = 1.5f;
    spu.WriteLsBe32(0x004u, enc_rrr(0xEu, 8, 5, 6, 7));
    spu.WriteLsBe32(0x008u, enc_rrr(0xFu, 9, 5, 6, 7));
    CHECK(spu.Step() && spu.State().gpr[8].f32[0] == 7.5f, "P61 SPU FMA op4=0xE");
    CHECK(spu.Step() && spu.State().gpr[9].f32[0] == 4.5f, "P61 SPU FMS op4=0xF");

    // CFLTS (scale 2^0 -> i8=173), CFLTU, CSFLT (i8=155), CUFLT
    spu.State().gpr[10].f32[0] = -42.5f;
    spu.State().gpr[11].f32[0] = 99.0f;
    spu.WriteLsBe32(0x00Cu, enc_op10(0x1D8u, 12, 10, 173)); // CFLTS
    spu.WriteLsBe32(0x010u, enc_op10(0x1D9u, 13, 11, 173)); // CFLTU
    spu.WriteLsBe32(0x014u, enc_op10(0x1DAu, 14, 12, 155)); // CSFLT
    spu.WriteLsBe32(0x018u, enc_op10(0x1DBu, 15, 13, 155)); // CUFLT
    spu.WriteLsBe32(0x01Cu, (0x08u << 25)); // HBRA
    spu.WriteLsBe32(0x020u, (0x09u << 25)); // HBRR
    CHECK(spu.Step() && static_cast<int32_t>(spu.State().gpr[12].u32[0]) == -42, "P61 SPU CFLTS");
    CHECK(spu.Step() && spu.State().gpr[13].u32[0] == 99u, "P61 SPU CFLTU");
    CHECK(spu.Step() && spu.State().gpr[14].f32[0] == -42.0f, "P61 SPU CSFLT");
    CHECK(spu.Step() && spu.State().gpr[15].f32[0] == 99.0f, "P61 SPU CUFLT");
    CHECK(spu.Step() && spu.Step(), "P61 SPU HBRA/HBRR branch hints succeed");
}

static void test_phase62_spu_dma_list_stall_and_sndsig() {
    SpuInterpreter spu;
    spu.Reset();
    std::vector<uint8_t> mem(4096, 0);
    spu.AttachMainMemory(mem.data(), static_cast<uint32_t>(mem.size()));

    // DMA list entry with stall-and-notify bit (0x80000000) set
    spu.WriteLsBe32(0x100u, 0x80000010u); // stall=1, size=16
    spu.WriteLsBe32(0x104u, 0x200u);      // eal=0x200
    mem[0x200] = 0x5Au;
    MfcCommand getl{0x300u, 0x100u, 0u, 8u, 2u, MFC_GETL_CMD};
    CHECK(spu.ExecuteMfcDma(getl) && spu.LocalStore()[0x300] == 0x5Au, "P62 MFC_GETL transfers data");
    CHECK((spu.State().mfc_list_stall_stat & (1u << 2u)) != 0u && (spu.State().event_status & 2u) != 0u,
          "P62 DMA list stall-and-notify sets stall stat and event bit");

    // MFC_SNDSIG / MFC_GETS / MFC_PUTS
    MfcCommand snd{0x300u, 0x400u, 0u, 16u, 3u, MFC_SNDSIG_CMD};
    CHECK(spu.ExecuteMfcDma(snd) && mem[0x400] == 0x5Au, "P62 MFC_SNDSIG transfers signal payload");
    MfcCommand gets{0x500u, 0x400u, 0u, 16u, 4u, MFC_GETS_CMD};
    CHECK(spu.ExecuteMfcDma(gets) && spu.LocalStore()[0x500] == 0x5Au, "P62 MFC_GETS transfers into LS");
}

static void test_phase63_lv2_ppu_context_table() {
    Lv2Bridge lv2;
    PpuState t1{}, t2{}, loaded{};
    t1.gpr[3] = 0x1111ULL; t1.cia = 0x10000u; t1.reservation_valid = true;
    t2.gpr[3] = 0x2222ULL; t2.cia = 0x20000u; t2.reservation_valid = true;
    lv2.SaveThreadContext(2, t2);
    CHECK(!lv2.SwitchThreadContext(1, 99, t1), "P63 SwitchThreadContext fails for missing tid");
    CHECK(lv2.SwitchThreadContext(1, 2, t1), "P63 SwitchThreadContext 1->2 succeeds");
    CHECK(t1.gpr[3] == 0x2222ULL && t1.cia == 0x20000u && !t1.reservation_valid,
          "P63 active state loaded tid 2 and cleared reservation");
    CHECK(lv2.LoadThreadContext(1, loaded) && loaded.gpr[3] == 0x1111ULL && !loaded.reservation_valid,
          "P63 saved tid 1 context preserved with reservation cleared");
    CHECK(lv2.ThreadContextSwitchCount() == 1u, "P63 context switch counter incremented");
}

static void test_phase64_lv2_mmapper_and_container_alloc() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(4u * 1024u * 1024u, 0);
    PpuState st{};
    auto rd32 = [&](uint32_t a) {
        return (uint32_t(mem[a]) << 24) | (uint32_t(mem[a+1]) << 16) | (uint32_t(mem[a+2]) << 8) | uint32_t(mem[a+3]);
    };

    st.gpr[3] = 0x100u; st.gpr[4] = 0x40000u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 324) == 0, "P64 create container");
    const uint32_t cid = rd32(0x100u);

    st.gpr[3] = 0x10000u; st.gpr[4] = cid; st.gpr[6] = 0x110u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 350) == 0, "P64 ALLOCATE_FROM_CONTAINER ok");
    const uint32_t caddr = rd32(0x110u);
    CHECK(caddr != 0u, "P64 container alloc returned non-zero addr");

    st.gpr[3] = 0x120u; st.gpr[4] = cid;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 343) == 0 && rd32(0x120u) == 0x30000u,
          "P64 container remaining size decremented");

    st.gpr[3] = caddr;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 331) == 0, "P64 SYS_MMAPPER_FREE_ADDRESS ok");

    st.gpr[3] = 0x80000u; st.gpr[4] = 1u; st.gpr[6] = 0x130u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 337) == 0 && rd32(0x130u) == 0x80000u,
          "P64 SYS_MMAPPER_SEARCH_AND_MAP ok");
}

static void test_phase65_vfs_savedata_roundtrip() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState st{};
    auto put_str = [&](uint32_t a, const char* s) { std::memcpy(mem.data() + a, s, std::strlen(s) + 1); };
    auto rd32 = [&](uint32_t a) {
        return (uint32_t(mem[a]) << 24) | (uint32_t(mem[a+1]) << 16) | (uint32_t(mem[a+2]) << 8) | uint32_t(mem[a+3]);
    };

    const char* path = "/dev_hdd0/home/00000001/savedata/HB065/SAVE.DAT";
    put_str(0x100u, path);

    // Block size
    st.gpr[3] = 0x100u; st.gpr[4] = 0x200u; st.gpr[5] = 0x210u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 823) == 0 && rd32(0x204u) == 4096u,
          "P65 SYS_FS_GET_BLOCK_SIZE returns 4096");

    // Not present yet
    st.gpr[3] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 834) != 0, "P65 SYS_FS_TEST missing returns ENOENT");

    // Create + write + fsync + close
    st.gpr[3] = 0x100u; st.gpr[4] = 0x42u; st.gpr[5] = 0x300u; // O_RDWR | O_CREAT
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 801) == 0, "P65 SYS_FS_OPEN create save");
    const uint32_t fd = rd32(0x300u);
    put_str(0x400u, "PS3SAVE65");
    st.gpr[3] = fd; st.gpr[4] = 0x400u; st.gpr[5] = 9u; st.gpr[6] = 0x310u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 803) == 0, "P65 SYS_FS_WRITE ok");
    st.gpr[3] = fd;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 820) == 0, "P65 SYS_FS_FSYNC ok");
    st.gpr[3] = fd;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 804) == 0, "P65 SYS_FS_CLOSE ok");

    // Exists now + reopen + readback
    st.gpr[3] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 834) == 0, "P65 SYS_FS_TEST exists after save");
    st.gpr[3] = 0x100u; st.gpr[4] = 0u; st.gpr[5] = 0x320u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 801) == 0, "P65 SYS_FS_OPEN reopen ok");
    const uint32_t fd2 = rd32(0x320u);
    st.gpr[3] = fd2; st.gpr[4] = 0x500u; st.gpr[5] = 9u; st.gpr[6] = 0x330u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 802) == 0 &&
              std::memcmp(mem.data() + 0x500u, "PS3SAVE65", 9) == 0,
          "P65 savedata readback matches written bytes");
}

static void test_phase66_prx_diagnostics() {
    PrxLoader loader;
    CHECK(loader.GetExportCount(0u) == 0u, "P66 GetExportCount returns 0 for missing handle");
    CHECK(loader.GetTotalRelocationsApplied() == 0u, "P66 GetTotalRelocationsApplied is 0 when empty");
    CHECK(!loader.HasUnresolvedSymbols(), "P66 HasUnresolvedSymbols is false when empty");
}

static void test_phase67_hle_fs_game_resc() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    CHECK(reg.FindSymbolName("cellFs", 0x718BF5F8u) == "cellFsOpen", "P67 cellFsOpen NID registered");
    CHECK(reg.FindSymbolName("cellResc", 0x28562605u) == "cellRescInit", "P67 cellRescInit NID registered");
    CHECK(reg.FindSymbolName("cellGame", 0xF52639EAu) == "cellGameBootCheck", "P67 cellGameBootCheck NID registered");
    CHECK(reg.RegisteredCount() >= 29u, "P67 core HLE registry has >= 29 functions");
}

static void test_phase68_shader_tex_ops() {
    using namespace rpcs3_wasm::rsx;
    RsxShaderTranslator tr;
    RsxShaderInsn sne{}; sne.op = RsxShaderOp::SNE; sne.num_src = 2; sne.dst_is_output = true;
    RsxShaderInsn txl{}; txl.op = RsxShaderOp::TXL; txl.num_src = 1; txl.tex_unit = 0; txl.dst_is_output = true;
    RsxShaderInsn txb{}; txb.op = RsxShaderOp::TXB; txb.num_src = 1; txb.tex_unit = 1; txb.dst_is_output = true;
    txb.is_end = true;
    auto res = tr.TranslateIR(RsxShaderStage::Fragment, {sne, txl, txb});
    CHECK(res.success &&
              res.wgsl.find("!= ") != std::string::npos &&
              res.wgsl.find("textureSampleLevel") != std::string::npos &&
              res.wgsl.find("textureSampleBias") != std::string::npos,
          "P68 RsxShaderTranslator emits WGSL for SNE, TXL, TXB");
    CHECK(res.used_textures.size() == 2u, "P68 TXL/TXB record used texture units");
}

static void test_phase69_webgpu_audio_input_integration() {
    using namespace rpcs3_wasm::rsx;
    // 1. RSX draw + shader + pipeline cache
    RsxCommandProcessor cp;
    RsxDrawCall dc{};
    cp.SetDrawCallback([&](const RsxDrawCall& d) { dc = d; });
    cp.ProcessMethod(NV4097_SET_DEPTH_TEST_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_BLEND_ENABLE, 1u);
    cp.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u);
    RsxShaderTranslator tr;
    auto fs = tr.GetDefaultFragmentShader();
    const uint64_t hash = PipelineKey::FromDrawCall(dc).ComputeHash();
    RsxPipelineCache cache;
    CHECK(fs.success && cache.Insert({hash, "vs", fs.wgsl, 0, 1}),
          "P69 RSX+Shader+PipelineCache integrated cleanly");

    // 2. AudioBridge master volume clamp & PCM roundtrip
    AudioBridge audio(1024);
    audio.SetMasterVolume(1.5f);
    CHECK(audio.MasterVolume() == 1.0f, "P69 AudioBridge volume clamps high to 1.0");
    audio.SetMasterVolume(-0.2f);
    CHECK(audio.MasterVolume() == 0.0f, "P69 AudioBridge volume clamps low to 0.0");
    audio.SetMasterVolume(0.5f);
    CHECK(audio.PushTestTone(440.0f, 256, 0.25f) == 256u, "P69 AudioBridge pushed 256 stereo frames");
    std::vector<float> pcm(512, 0.0f);
    CHECK(audio.PullFrames(pcm.data(), 256) == 256u, "P69 AudioBridge pulled 256 stereo frames");

    // 3. InputBridge connect, press edge, rumble
    InputBridge input;
    PadState ps{};
    ps.connected = true;
    ps.buttons = 0x0001u;
    input.UpdatePad(0, ps);
    input.SetRumble(0, 64, 192);
    CHECK(input.ConnectedCount() == 1u && (input.GetPressedEdges(0) & 0x0001u) != 0u &&
              input.GetRumbleSmall(0) == 64u && input.GetRumbleLarge(0) == 192u,
          "P69 InputBridge connect + pressed edge + rumble ok");
}

static void test_phase70_comprehensive_homebrew_e2e() {
    auto build_elf = [](const std::vector<uint32_t>& code, const std::string& msg) -> std::vector<uint8_t> {
        std::vector<uint8_t> elf(0x300, 0);
        auto w16 = [&](size_t o, uint16_t v) { elf[o] = v >> 8; elf[o+1] = v & 0xFF; };
        auto w32 = [&](size_t o, uint32_t v) { elf[o] = v >> 24; elf[o+1] = (v >> 16) & 0xFF; elf[o+2] = (v >> 8) & 0xFF; elf[o+3] = v & 0xFF; };
        auto w64 = [&](size_t o, uint64_t v) { w32(o, uint32_t(v >> 32)); w32(o + 4, uint32_t(v)); };
        elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 2; elf[6] = 1;
        w16(16, 2); w16(18, 21); w32(20, 1);
        w64(24, 0x10000ULL); w64(32, 64ULL);
        w16(52, 64); w16(54, 56); w16(56, 1);
        w32(64, 1); w32(68, 7);
        w64(72, 0x100ULL); w64(80, 0x10000ULL); w64(88, 0x10000ULL);
        w64(96, 0x200ULL); w64(104, 0x200ULL); w64(112, 0x1000ULL);
        for (size_t i = 0; i < code.size(); ++i) w32(0x100 + i * 4, code[i]);
        std::memcpy(elf.data() + 0x200, msg.data(), std::min<size_t>(msg.size(), 63));
        return elf;
    };
    auto li = [](uint32_t rt, int16_t imm) -> uint32_t { return (14u << 26) | (rt << 21) | uint16_t(imm); };
    auto lis = [](uint32_t rt, int16_t imm) -> uint32_t { return (15u << 26) | (rt << 21) | uint16_t(imm); };
    auto ori = [](uint32_t ra, uint32_t rs, uint16_t imm) -> uint32_t { return (24u << 26) | (rs << 21) | (ra << 16) | imm; };
    constexpr uint32_t SC = 0x44000002u;

    // 1. Two independent Homebrew ELF64 boots + VFS savedata roundtrip + PPU context switch
    PpuInterpreter ppu(0x400000u);
    Lv2Bridge lv2;
    std::string tty;
    lv2.SetTtyCallback([&](const std::string& s) { tty += s; });
    ppu.SetSyscallHandler([&](PpuState& s, uint64_t n) { return lv2.HandleSyscall(s, ppu.MemoryData(), ppu.MemorySize(), n); });
    auto elf1 = build_elf({
        li(3, 1), lis(4, 1), ori(4, 4, 0x0100), li(5, 6), li(6, 0x0200), li(11, 403), SC,
        li(3, 0), li(11, 3), SC
    }, "HB70A\n");
    CHECK(Elf64Loader::LoadIntoPpu(ppu, elf1.data(), elf1.size()).success, "P70 ELF1 loaded");
    ppu.Run(32);
    CHECK(lv2.ProcessExited() && lv2.ExitCode() == 0 && tty == "HB70A\n", "P70 ELF1 executed TTY+EXIT(0)");

    PpuState saved_ctx{};
    ppu.SaveContext(saved_ctx);
    lv2.SaveThreadContext(1, saved_ctx);
    PpuState worker_ctx{};
    worker_ctx.gpr[3] = 0x70ULL;
    lv2.SaveThreadContext(2, worker_ctx);
    CHECK(lv2.SwitchThreadContext(1, 2, ppu.State()) && ppu.State().gpr[3] == 0x70ULL,
          "P70 cooperative PPU thread context switch ok");

    // 2. SPU op10 + MFC DMA + RSX/WebGPU PipelineKey + Audio + Input + SELF rejection
    SpuInterpreter spu;
    spu.AttachMainMemory(ppu.MemoryData(), ppu.MemorySize());
    spu.State().gpr[1].f32[0] = 12.0f;
    spu.WriteLsBe32(0x000u, (0x1D8u << 22) | (173u << 14) | (1u << 7) | 2u); // CFLTS
    CHECK(spu.Step() && static_cast<int32_t>(spu.State().gpr[2].u32[0]) == 12, "P70 SPU CFLTS ok");

    PrxLoader prx;
    const uint8_t drm_hdr[8] = {'S', 'C', 'E', '\0', 0, 0, 0, 2};
    CHECK(prx.LoadModule(ppu.MemoryData(), ppu.MemorySize(), 0x100000u, drm_hdr, sizeof(drm_hdr), "drm.sprx").is_encrypted_self,
          "P70 encrypted SCE\\0 rejected explicitly");

    AudioBridge audio(512);
    InputBridge input;
    PadState pad{}; pad.connected = true; pad.buttons = 0x0008u;
    input.UpdatePad(0, pad);
    CHECK(audio.PushTestTone(440.0f, 128, 0.25f) == 128u && input.ConnectedCount() == 1u,
          "P70 AudioBridge + InputBridge active");
}

static void test_phase71_spu_complete_tables() {
    SpuInterpreter spu;
    spu.Reset();
    auto enc_op8 = [](uint32_t op8, uint32_t rt, uint32_t ra, uint32_t i10) -> uint32_t {
        return (op8 << 24) | ((i10 & 0x3FFu) << 14) | ((ra & 0x7Fu) << 7) | (rt & 0x7Fu);
    };
    auto enc_op9 = [](uint32_t op9, uint32_t rt, uint32_t i16) -> uint32_t {
        return (op9 << 23) | ((i16 & 0xFFFFu) << 7) | (rt & 0x7Fu);
    };

    // MPYUI (op8=0x75): 10 * 5 = 50
    spu.State().gpr[1].u32[0] = 10u;
    spu.WriteLsBe32(0x000u, enc_op8(0x75u, 2, 1, 5));
    CHECK(spu.Step() && spu.State().gpr[2].u32[0] == 50u, "P71 SPU MPYUI");

    // ILH (op9=0x83)
    spu.WriteLsBe32(0x004u, enc_op9(0x83u, 3, 0x1234u));
    CHECK(spu.Step() && spu.State().gpr[3].u16[0] == 0x1234u && spu.State().gpr[3].u16[7] == 0x1234u,
          "P71 SPU ILH splats halfword");

    // FSMBI (op9=0x65): bit 0 -> byte 15 = 0xFF, bit 1 -> byte 14 = 0x00
    spu.WriteLsBe32(0x008u, enc_op9(0x65u, 4, 0x0001u));
    CHECK(spu.Step() && spu.State().gpr[4].u8[15] == 0xFFu && spu.State().gpr[4].u8[14] == 0x00u,
          "P71 SPU FSMBI");

    // STQA (0x41) -> LQA (0x61) at aligned addr 0x200 (i16 = 0x80)
    spu.WriteLsBe32(0x00Cu, enc_op9(0x41u, 3, 0x80u));
    spu.WriteLsBe32(0x010u, enc_op9(0x61u, 5, 0x80u));
    CHECK(spu.Step() && spu.Step() && spu.State().gpr[5].u16[0] == 0x1234u, "P71 SPU STQA/LQA roundtrip");

    // BRASL (0x62) -> jumps to 0x100 (i16=0x40), links PC+4=0x018
    spu.WriteLsBe32(0x014u, enc_op9(0x62u, 6, 0x40u));
    CHECK(spu.Step() && spu.State().pc == 0x100u && spu.State().gpr[6].u32[0] == 0x018u, "P71 SPU BRASL");

    // BRHZ (0x44) taken when u16[1]==0, BRHNZ (0x46) taken when u16[1]!=0
    spu.State().gpr[7].u16[1] = 0u;
    spu.WriteLsBe32(0x100u, enc_op9(0x44u, 7, 4u)); // -> 0x110
    CHECK(spu.Step() && spu.State().pc == 0x110u, "P71 SPU BRHZ taken");
    spu.State().gpr[7].u16[1] = 1u;
    spu.WriteLsBe32(0x110u, enc_op9(0x46u, 7, 4u)); // -> 0x120
    CHECK(spu.Step() && spu.State().pc == 0x120u, "P71 SPU BRHNZ taken");
}

static void test_phase72_ppu_float_update_ls() {
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto enc_d = [](uint32_t op, uint32_t fr, uint32_t ra, int16_t d) -> uint32_t {
        return (op << 26) | ((fr & 0x1Fu) << 21) | ((ra & 0x1Fu) << 16) | uint16_t(d);
    };
    ppu.State().gpr[3] = 0x1000u;
    ppu.State().fpr[1] = 2.5;
    ppu.State().fpr[2] = -7.25;
    ppu.WriteBe32(0x000u, enc_d(53u, 1, 3, 16));  // STFSU f1, 16(r3) -> r3=0x1010
    ppu.WriteBe32(0x004u, enc_d(55u, 2, 3, 16));  // STFDU f2, 16(r3) -> r3=0x1020
    ppu.WriteBe32(0x008u, enc_d(51u, 4, 3, 0));   // LFDU  f4, 0(r3)
    ppu.WriteBe32(0x00Cu, enc_d(49u, 3, 3, -16)); // LFSU  f3, -16(r3) -> r3=0x1010
    CHECK(ppu.Step() && ppu.State().gpr[3] == 0x1010u, "P72 PPU STFSU updates base");
    CHECK(ppu.Step() && ppu.State().gpr[3] == 0x1020u, "P72 PPU STFDU updates base");
    CHECK(ppu.Step() && ppu.State().fpr[4] == -7.25, "P72 PPU LFDU reads back double");
    CHECK(ppu.Step() && ppu.State().fpr[3] == 2.5 && ppu.State().gpr[3] == 0x1010u,
          "P72 PPU LFSU reads back float and updates base");
}

static void test_phase73_lv2_process_and_timebase() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState st{};
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 2) == 2, "P73 SYS_PROCESS_GET_STATUS returns RUN");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 147) == 79800000LL,
          "P73 SYS_TIME_GET_TIMEBASE_FREQUENCY returns 79.8 MHz");
    st.gpr[3] = 0x85u; st.gpr[4] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 12) == 0,
          "P73 SYS_PROCESS_GET_NUMBER_OF_OBJECT succeeds");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 30) != 0,
          "P73 SYS_PROCESS_GET_PARAMSFO returns ENOENT when absent");
}

static void test_phase74_hle_psl1ght_nids() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    bool ok = false;
    CHECK(reg.Invoke("cellGcmSys", 0x15BAE46Bu, 0x123u, 0, 0, 0, ok) == 0x200 && ok,
          "P74 cellGcmGetTiledPitchSize aligns to 256B");
    CHECK(reg.FindSymbolName("cellGcmSys", 0xE315A0B2u) == "cellGcmGetConfiguration",
          "P74 cellGcmGetConfiguration registered");
    CHECK(reg.FindSymbolName("cellAudio", 0xCD7BC431u) == "cellAudioPortOpen",
          "P74 cellAudioPortOpen registered");
    CHECK(reg.FindSymbolName("cellPad", 0x8B72CDA1u) == "cellPadGetData",
          "P74 cellPadGetData registered");
    CHECK(reg.FindSymbolName("cellSysutil", 0x9D98AFA0u) == "cellSysutilRegisterCallback",
          "P74 cellSysutilRegisterCallback registered");
    CHECK(reg.RegisteredCount() >= 39u, "P74 core HLE registry has >= 39 functions");
}

static void test_phase75_rsx_render_state_compat() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    RsxDrawCall captured{};
    cp.SetDrawCallback([&](const RsxDrawCall& dc) { captured = dc; });
    cp.ProcessMethod(NV4097_SET_POLY_OFFSET_FILL_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_LOGIC_OP_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_STENCIL_FUNC, 0x0202u); // GL_EQUAL
    cp.ProcessMethod(NV4097_DRAW_INDEX_ARRAY, (2u << 24) | 0u);
    CHECK(captured.poly_offset_fill_enable && captured.logic_op_enable &&
              captured.stencil_func == 0x0202u,
          "P75 RSX poly_offset_fill_enable, logic_op_enable, and stencil_func propagated");
}

static void test_phase76_ppu_indexed_float_ls() {
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto enc_x = [](uint32_t fr, uint32_t ra, uint32_t rb, uint32_t xo) -> uint32_t {
        return (31u << 26) | ((fr & 0x1Fu) << 21) | ((ra & 0x1Fu) << 16) | ((rb & 0x1Fu) << 11) | (xo << 1);
    };
    ppu.State().gpr[3] = 0x1000u;
    ppu.State().gpr[4] = 0x20u;
    ppu.State().fpr[1] = 3.5;
    ppu.State().fpr[2] = -9.125;
    ppu.WriteBe32(0x000u, enc_x(1, 3, 4, 663u)); // STFSX
    ppu.WriteBe32(0x004u, enc_x(3, 3, 4, 535u)); // LFSX
    ppu.WriteBe32(0x008u, enc_x(2, 3, 4, 759u)); // STFDUX -> r3=0x1020
    ppu.WriteBe32(0x00Cu, enc_x(4, 3, 4, 599u)); // LFDX at r3+r4 (use r0=0)
    ppu.State().gpr[5] = 0x0u;
    ppu.WriteBe32(0x00Cu, enc_x(4, 3, 5, 599u)); // LFDX f4, r3, r5
    ppu.WriteBe32(0x010u, enc_x(5, 3, 4, 695u)); // STFSUX -> r3=0x1040
    ppu.WriteBe32(0x014u, enc_x(6, 3, 5, 567u)); // LFSUX  -> r3=0x1040
    ppu.WriteBe32(0x018u, enc_x(7, 3, 5, 631u)); // LFDUX  -> r3=0x1040
    CHECK(ppu.Step() && ppu.Step() && ppu.State().fpr[3] == 3.5, "P76 PPU STFSX/LFSX roundtrip");
    CHECK(ppu.Step() && ppu.State().gpr[3] == 0x1020u, "P76 PPU STFDUX updates base");
    CHECK(ppu.Step() && ppu.State().fpr[4] == -9.125, "P76 PPU LFDX reads back double");
    CHECK(ppu.Step() && ppu.State().gpr[3] == 0x1040u, "P76 PPU STFSUX updates base");
    CHECK(ppu.Step() && ppu.Step(), "P76 PPU LFSUX/LFDUX execute cleanly");
}

static void test_phase77_ppu_carry_and_fpscr() {
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto enc_xo = [](uint32_t op, uint32_t rd, uint32_t ra, uint32_t xo) -> uint32_t {
        return (op << 26) | ((rd & 0x1Fu) << 21) | ((ra & 0x1Fu) << 16) | (xo << 1);
    };
    // ADDZE: 10 + CA(1) = 11
    ppu.State().gpr[3] = 10ULL;
    ppu.State().xer = 0x20000000u; // XER[CA]
    ppu.WriteBe32(0x000u, enc_xo(31u, 4, 3, 202u)); // ADDZE r4, r3
    CHECK(ppu.Step() && ppu.State().gpr[4] == 11ULL && (ppu.State().xer & 0x20000000u) == 0u,
          "P77 PPU ADDZE adds CA and clears CA");

    // ADDME: 10 + (-1) + CA(0) = 9 (sets CA=1)
    ppu.WriteBe32(0x004u, enc_xo(31u, 5, 3, 234u)); // ADDME r5, r3
    CHECK(ppu.Step() && ppu.State().gpr[5] == 9ULL && (ppu.State().xer & 0x20000000u) != 0u,
          "P77 PPU ADDME computes a + (-1) + CA");

    // SUBFZE: ~10 + CA(1) = -10
    ppu.WriteBe32(0x008u, enc_xo(31u, 6, 3, 200u)); // SUBFZE r6, r3
    CHECK(ppu.Step() && static_cast<int64_t>(ppu.State().gpr[6]) == -10,
          "P77 PPU SUBFZE computes ~ra + CA");

    // MTFSFI CRFD=7, IMM=0xA -> MCRFS CRFD=0, CRFS=7
    ppu.WriteBe32(0x00Cu, (63u << 26) | (7u << 23) | (0xAu << 12) | (134u << 1));
    ppu.WriteBe32(0x010u, (63u << 26) | (0u << 23) | (7u << 18) | (64u << 1));
    CHECK(ppu.Step() && (ppu.State().fpscr & 0xFu) == 0xAu, "P77 PPU MTFSFI sets FPSCR nibble");
    CHECK(ppu.Step() && ((ppu.State().cr >> 28) & 0xFu) == 0xAu, "P77 PPU MCRFS copies FPSCR field to CR");
}

static void test_phase78_hle_media_net_savedata() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    CHECK(reg.FindSymbolName("cellPngDec", 0x157D30C5u) == "cellPngDecCreate", "P78 cellPngDecCreate registered");
    CHECK(reg.FindSymbolName("cellJpgDec", 0xA7978F59u) == "cellJpgDecCreate", "P78 cellJpgDecCreate registered");
    CHECK(reg.FindSymbolName("cellFont", 0x7A0A83C4u) == "cellFontInitLibrary", "P78 cellFontInitLibrary registered");
    CHECK(reg.FindSymbolName("cellNetCtl", 0xBD5A59FCu) == "cellNetCtlInit", "P78 cellNetCtlInit registered");
    CHECK(reg.FindSymbolName("cellSaveData", 0x2A8EADA2u) == "cellSaveDataListSave2", "P78 cellSaveDataListSave2 registered");
    CHECK(reg.RegisteredCount() >= 53u, "P78 core HLE registry has >= 53 functions");
}

static void test_phase79_rsx_vertex_fog_pipeline_key() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    RsxDrawCall dc{};
    cp.SetDrawCallback([&](const RsxDrawCall& d) { dc = d; });
    cp.ProcessMethod(NV4097_SET_SHADE_MODE, 0x1D00u); // GL_FLAT
    cp.ProcessMethod(NV4097_SET_FOG_MODE, 0x0801u);   // GL_EXP2
    cp.ProcessMethod(NV4097_SET_VERTEX_DATA_ARRAY_OFFSET0, 0x00100000u);
    cp.ProcessMethod(NV4097_SET_VERTEX_DATA_ARRAY_FORMAT0, 0x00000032u);
    cp.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u);
    CHECK(dc.shade_mode == 0x1D00u && dc.fog_mode == 0x0801u &&
              dc.vertex0_offset == 0x00100000u && dc.vertex0_format == 0x32u,
          "P79 RSX shade_mode, fog_mode, and vertex0 offset/format propagated");

    RsxDrawCall base{};
    CHECK(PipelineKey::FromDrawCall(dc).ComputeHash() != PipelineKey::FromDrawCall(base).ComputeHash(),
          "P79 PipelineKey hash differentiates fog/shade/vertex0 state");
}

static void test_phase81_stateful_hle_lifecycles() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    bool ok = false;

    // cellGcmSys flip status transitions
    CHECK(reg.Invoke("cellGcmSys", 0x72A577CEu, 0, 0, 0, 0, ok) == 0, "P81 cellGcmGetFlipStatus initially 0");
    CHECK(reg.Invoke("cellGcmSys", 0xDC09357Eu, 0, 0, 0, 0, ok) == 0, "P81 cellGcmSetFlip ok");
    CHECK(reg.Invoke("cellGcmSys", 0x72A577CEu, 0, 0, 0, 0, ok) == 1, "P81 cellGcmGetFlipStatus pending after SetFlip");
    CHECK(reg.Invoke("cellGcmSys", 0xB2E761D4u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellGcmSys", 0x72A577CEu, 0, 0, 0, 0, ok) == 0,
          "P81 cellGcmResetFlipStatus clears pending flag");

    // cellAudio init/open/start/stop/close/quit lifecycle
    CHECK(reg.Invoke("cellAudio", 0xCA5AC370u, 0, 0, 0, 0, ok) != 0, "P81 cellAudioQuit fails before Init");
    CHECK(reg.Invoke("cellAudio", 0x0B168F92u, 0, 0, 0, 0, ok) == 0, "P81 cellAudioInit ok");
    CHECK(reg.Invoke("cellAudio", 0x0B168F92u, 0, 0, 0, 0, ok) != 0, "P81 double cellAudioInit returns ALREADY_INIT");
    const int64_t port = reg.Invoke("cellAudio", 0xCD7BC431u, 0, 0, 0, 0, ok);
    CHECK(port >= 0 && reg.Invoke("cellAudio", 0x74A66AF0u, port, 0, 0, 0, ok) == 0, "P81 cellAudioPortOpen + GetPortConfig ok");
    CHECK(reg.Invoke("cellAudio", 0x89BE28F2u, port, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellAudio", 0x5B1E2C73u, port, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellAudio", 0x4129FE2Du, port, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellAudio", 0xCA5AC370u, 0, 0, 0, 0, ok) == 0,
          "P81 cellAudio start/stop/close/quit lifecycle ok");

    // cellPad + cellNetCtl + cellSysutil callbacks
    CHECK(reg.Invoke("cellPad", 0x8B72CDA1u, 0, 0, 0, 0, ok) != 0, "P81 cellPadGetData fails before Init");
    CHECK(reg.Invoke("cellPad", 0x1CF98800u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellPad", 0x8B72CDA1u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellPad", 0x4D9B75D5u, 0, 0, 0, 0, ok) == 0,
          "P81 cellPad lifecycle ok");
    CHECK(reg.Invoke("cellNetCtl", 0x8B3EBA69u, 0, 0, 0, 0, ok) != 0 &&
              reg.Invoke("cellNetCtl", 0xBD5A59FCu, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellNetCtl", 0x8B3EBA69u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellNetCtl", 0x105EE2CBu, 0, 0, 0, 0, ok) == 0,
          "P81 cellNetCtl lifecycle ok");
    CHECK(reg.Invoke("cellSysutil", 0x9D98AFA0u, 0, 0x1234, 0, 0, ok) == 0 &&
              reg.Invoke("cellSysutil", 0x9D98AFA0u, 4, 0x1234, 0, 0, ok) != 0 &&
              reg.Invoke("cellSysutil", 0x02FF3C1Bu, 0, 0, 0, 0, ok) == 0,
          "P81 cellSysutil callback slot bounds enforced");
}

static void test_phase82_ppu_sradi_srad_mfocrf_rldcl() {
    auto enc_x = [](uint32_t op, uint32_t rs, uint32_t ra, uint32_t rb, uint32_t xo, uint32_t rc) {
        return (op << 26) | (rs << 21) | (ra << 16) | (rb << 11) | (xo << 1) | rc;
    };
    auto enc_sradi = [](uint32_t rs, uint32_t ra, uint32_t sh, uint32_t rc) {
        return (31u << 26) | (rs << 21) | (ra << 16) | ((sh & 0x1Fu) << 11) | (413u << 2) | (((sh >> 5) & 1u) << 1) | rc;
    };
    auto enc_mds = [](uint32_t rs, uint32_t ra, uint32_t rb, uint32_t mb_or_me, uint32_t xo, uint32_t rc) {
        const uint32_t m_enc = ((mb_or_me & 0x1Fu) << 1) | ((mb_or_me >> 5) & 1u);
        return (30u << 26) | (rs << 21) | (ra << 16) | (rb << 11) | (m_enc << 5) | (xo << 1) | rc;
    };

    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };

    // SRADI negative with dropped 1-bit -> sets XER[CA]
    st.gpr[3] = static_cast<uint64_t>(-5LL);
    st.xer = 0;
    CHECK(exec1(enc_sradi(3, 4, 1, 1)), "P82 SRADI sh=1 exec");
    CHECK(static_cast<int64_t>(st.gpr[4]) == -3LL, "P82 SRADI -5>>1 == -3");
    CHECK((st.xer & 0x20000000u) != 0, "P82 SRADI sets XER[CA] when negative bits shifted out");
    CHECK(((st.cr >> 28) & 0xFu) == 0x8u, "P82 SRADI. sets CR0 LT");

    // SRADI with sh >= 32 (bit 1 = 1)
    st.gpr[3] = 0x8000000000000000ULL;
    st.xer = 0;
    CHECK(exec1(enc_sradi(3, 4, 60, 0)), "P82 SRADI sh=60 exec");
    CHECK(st.gpr[4] == 0xFFFFFFFFFFFFFFF8ULL, "P82 SRADI sh=60 sign-extends");
    CHECK((st.xer & 0x20000000u) == 0, "P82 SRADI sh=60 clears XER[CA] when only zeros dropped");

    // SRAD (op=31, xo=794) including sh>=64 clamp
    st.gpr[3] = static_cast<uint64_t>(-17LL);
    st.gpr[5] = 2u;
    CHECK(exec1(enc_x(31, 3, 4, 5, 794, 1)), "P82 SRAD sh=2 exec");
    CHECK(static_cast<int64_t>(st.gpr[4]) == -5LL, "P82 SRAD -17>>2 == -5");
    CHECK((st.xer & 0x20000000u) != 0, "P82 SRAD sets XER[CA]");

    st.gpr[5] = 65u;
    CHECK(exec1(enc_x(31, 3, 4, 5, 794, 0)), "P82 SRAD sh=65 exec");
    CHECK(st.gpr[4] == 0xFFFFFFFFFFFFFFFFULL, "P82 SRAD negative sh>=64 yields -1");
    CHECK((st.xer & 0x20000000u) != 0, "P82 SRAD negative sh>=64 sets XER[CA]");

    // SRAW & SRAWI XER[CA]
    st.gpr[3] = 0xFFFFFFFDULL; // -3
    st.gpr[5] = 1u;
    st.xer = 0;
    CHECK(exec1(enc_x(31, 3, 4, 5, 792, 0)) && static_cast<int64_t>(st.gpr[4]) == -2LL && (st.xer & 0x20000000u) != 0,
          "P82 SRAW sets XER[CA] correctly");
    st.xer = 0;
    CHECK(exec1(enc_x(31, 3, 4, 1, 824, 0)) && static_cast<int64_t>(st.gpr[4]) == -2LL && (st.xer & 0x20000000u) != 0,
          "P82 SRAWI sets XER[CA] correctly");

    // MTOCRF / MFOCRF / MFCR
    st.cr = 0x12345678u;
    st.gpr[6] = 0xAAAAAAAAULL;
    // MTOCRF CR1 (fxm=0x40, bit 20 = 1)
    CHECK(exec1((31u << 26) | (6u << 21) | (1u << 20) | (0x40u << 12) | (144u << 1)), "P82 MTOCRF exec");
    CHECK(st.cr == 0x1A345678u, "P82 MTOCRF updates only CR1");
    // MFOCRF CR1 (fxm=0x40, bit 20 = 1)
    CHECK(exec1((31u << 26) | (7u << 21) | (1u << 20) | (0x40u << 12) | (19u << 1)), "P82 MFOCRF exec");
    CHECK(st.gpr[7] == 0x0A000000ULL, "P82 MFOCRF masks to CR1");
    // MFCR (bit 20 = 0)
    CHECK(exec1((31u << 26) | (8u << 21) | (19u << 1)), "P82 MFCR exec");
    CHECK(st.gpr[8] == 0x1A345678ULL, "P82 MFCR returns full CR");

    // RLDCL (op=30, xo=8) & RLDCR (op=30, xo=9)
    st.gpr[3] = 0x0123456789ABCDEFULL;
    st.gpr[5] = 8u;
    CHECK(exec1(enc_mds(3, 4, 5, 32u, 8u, 0)), "P82 RLDCL exec");
    CHECK(st.gpr[4] == 0x00000000ABCDEF01ULL, "P82 RLDCL rotl=8 mb=32 mask");
    CHECK(exec1(enc_mds(3, 4, 5, 31u, 9u, 0)), "P82 RLDCR exec");
    CHECK(st.gpr[4] == 0x2345678900000000ULL, "P82 RLDCR rotl=8 me=31 mask");
}

static void test_phase83_rsx_shader_ops_and_modifiers() {
    using namespace rpcs3_wasm::rsx;
    RsxShaderTranslator tr;

    RsxShaderInsn lit{};
    lit.op = RsxShaderOp::LIT; lit.num_src = 1; lit.dst_index = 1;
    lit.src[0].abs_val = true; lit.src[0].negate = true;
    lit.saturate = true;

    RsxShaderInsn dst{};
    dst.op = RsxShaderOp::DST; dst.num_src = 2; dst.dst_index = 2;

    RsxShaderInsn dph{};
    dph.op = RsxShaderOp::DPH; dph.num_src = 2; dph.dst_index = 3;

    RsxShaderInsn ssg{};
    ssg.op = RsxShaderOp::SSG; ssg.num_src = 1; ssg.dst_index = 4;

    RsxShaderInsn txl0{};
    txl0.op = RsxShaderOp::TXL; txl0.num_src = 1; txl0.tex_unit = 0; txl0.dst_is_output = true;
    RsxShaderInsn txb0{};
    txb0.op = RsxShaderOp::TXB; txb0.num_src = 1; txb0.tex_unit = 0; txb0.dst_is_output = true;
    txb0.is_end = true;

    auto res = tr.TranslateIR(RsxShaderStage::Fragment, {lit, dst, dph, ssg, txl0, txb0});
    CHECK(res.success && res.errors.empty(), "P83 RsxShaderTranslator LIT/DST/DPH/SSG/TXL/TXB succeeds");
    CHECK(res.wgsl.find("pow(max(") != std::string::npos && res.wgsl.find("1e-6") != std::string::npos,
          "P83 LIT guards pow() base with epsilon");
    CHECK(res.wgsl.find("abs(") != std::string::npos && res.wgsl.find("(-(") != std::string::npos &&
              res.wgsl.find("clamp(") != std::string::npos,
          "P83 abs/negate/saturate modifiers emitted");
    CHECK(res.wgsl.find("sign(") != std::string::npos &&
              res.wgsl.find("dot(vec4<f32>(") != std::string::npos,
          "P83 SSG and DPH emitted");
    CHECK(res.wgsl.find("textureSampleLevel(tex0, samp0") != std::string::npos &&
              res.wgsl.find("textureSampleBias(tex0, samp0") != std::string::npos &&
              res.used_textures.size() == 1u,
          "P83 TXL/TXB use consistent tex0/samp0 bindings and deduplicate");
}

static void test_phase84_lv2_prx_hle_stateful_e2e() {
    // 1. PRX multi-module load & explicit encrypted SPRX rejection
    std::vector<uint8_t> mem(0x400000u, 0); // 4 MiB (bump_alloc_ptr_ starts at 0x200000)
    PrxLoader loader;

    const uint8_t enc_sprx[8] = {'S', 'C', 'E', '\0', 0, 0, 0, 2};
    auto rej = loader.LoadModule(mem.data(), uint32_t(mem.size()), 0x10000u, enc_sprx, sizeof(enc_sprx), "enc.sprx");
    CHECK(!rej.success && rej.is_encrypted_self, "P84 encrypted SPRX explicitly rejected");

    // 2. LV2 syscall sequence with TTY capture
    Lv2Bridge lv2;
    std::string tty_out;
    lv2.SetTtyCallback([&](const std::string& s) { tty_out += s; });

    PpuState st{};
    // Write "P84-OK" into guest memory at 0x001000
    const char msg[] = "P84-OK";
    std::memcpy(mem.data() + 0x001000u, msg, 6u);
    st.gpr[3] = 1u;          // stdout
    st.gpr[4] = 0x001000u;   // buf
    st.gpr[5] = 6u;          // len
    st.gpr[6] = 0x001100u;   // written_ptr
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 403u) == 0, "P84 SYS_TTY_WRITE handled");
    CHECK(tty_out == "P84-OK", "P84 TTY output captured accurately");

    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 1u) != 0, "P84 SYS_PROCESS_GETPID returns non-zero PID");

    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 147u) == 79800000LL,
          "P84 Cell timebase frequency == 79.8 MHz");

    // SYS_MEMORY_ALLOCATE (348): 64 KiB
    st.gpr[3] = 0x10000u;
    st.gpr[4] = 0x200u;
    st.gpr[5] = 0x001200u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 348u) == 0, "P84 SYS_MEMORY_ALLOCATE handled");
    CHECK(read_be32(mem.data() + 0x001200u) >= 0x00200000u,
          "P84 SYS_MEMORY_ALLOCATE returns valid guest address");

    // 3. Full stateful HLE multi-module lifecycle (init -> active -> double-init error -> shutdown)
    HleModuleRegistry hle;
    hle.RegisterCoreModules();
    bool ok = false;
    CHECK(hle.RegisteredCount() >= 53u, "P84 HLE registry has >= 53 NIDs");

    CHECK(hle.Invoke("cellAudio", 0x0B168F92u, 0, 0, 0, 0, ok) == 0 && ok, "P84 cellAudioInit");
    CHECK(hle.Invoke("cellAudio", 0x0B168F92u, 0, 0, 0, 0, ok) != 0 && ok, "P84 double cellAudioInit rejected");
    const int64_t ap = hle.Invoke("cellAudio", 0xCD7BC431u, 0, 0, 0, 0, ok);
    CHECK(ap >= 0 && hle.Invoke("cellAudio", 0x89BE28F2u, ap, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellAudio", 0x5B1E2C73u, ap, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellAudio", 0x4129FE2Du, ap, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellAudio", 0xCA5AC370u, 0, 0, 0, 0, ok) == 0,
          "P84 cellAudio full lifecycle");

    CHECK(hle.Invoke("cellPad", 0x1CF98800u, 2, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellPad", 0xA703A51Du, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellPad", 0x4D9B75D5u, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellPad", 0x8B72CDA1u, 0, 0, 0, 0, ok) != 0,
          "P84 cellPad init/getinfo/end/error-after-end");

    CHECK(hle.Invoke("cellGcmSys", 0xDC09357Eu, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellGcmSys", 0x72A577CEu, 0, 0, 0, 0, ok) == 1 &&
              hle.Invoke("cellGcmSys", 0xB2E761D4u, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellGcmSys", 0x72A577CEu, 0, 0, 0, 0, ok) == 0,
          "P84 cellGcmSys flip status cycle");

    CHECK(hle.Invoke("cellNetCtl", 0xBD5A59FCu, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellNetCtl", 0x8B3EBA69u, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellNetCtl", 0x105EE2CBu, 0, 0, 0, 0, ok) == 0 &&
              hle.Invoke("cellNetCtl", 0x8B3EBA69u, 0, 0, 0, 0, ok) != 0,
          "P84 cellNetCtl init/getstate/term/error-after-term");
}

static void test_phase86_ppu_indexed_integer_ls() {
    auto enc_x = [](uint32_t rd, uint32_t ra, uint32_t rb, uint32_t xo) {
        return (31u << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (xo << 1);
    };
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };

    // STDUX / LDUX
    st.gpr[3] = 0x0102030405060708ULL;
    st.gpr[4] = 0x1000u;
    st.gpr[5] = 0x10u;
    CHECK(exec1(enc_x(3, 4, 5, 181u)) && st.gpr[4] == 0x1010u, "P86 STDUX updates base register");
    st.gpr[4] = 0x1000u;
    CHECK(exec1(enc_x(6, 4, 5, 53u)) && st.gpr[6] == 0x0102030405060708ULL && st.gpr[4] == 0x1010u,
          "P86 LDUX loads 64-bit BE and updates base");

    // STWUX / LWZUX / LWAX / LWAUX
    st.gpr[3] = 0xFFFFFF80ULL; // -128
    st.gpr[4] = 0x2000u;
    st.gpr[5] = 8u;
    CHECK(exec1(enc_x(3, 4, 5, 183u)) && st.gpr[4] == 0x2008u, "P86 STWUX updates base");
    st.gpr[4] = 0x2000u;
    CHECK(exec1(enc_x(7, 4, 5, 55u)) && st.gpr[7] == 0xFFFFFF80ULL && st.gpr[4] == 0x2008u,
          "P86 LWZUX zero-extends and updates base");
    CHECK(exec1(enc_x(8, 0, 4, 341u)) && static_cast<int64_t>(st.gpr[8]) == -128LL,
          "P86 LWAX sign-extends with ra==0 base 0");
    st.gpr[4] = 0x2000u;
    CHECK(exec1(enc_x(9, 4, 5, 373u)) && static_cast<int64_t>(st.gpr[9]) == -128LL && st.gpr[4] == 0x2008u,
          "P86 LWAUX sign-extends and updates base");

    // STHUX / LHZUX / LHAUX
    st.gpr[3] = 0xFFF0ULL; // -16
    st.gpr[4] = 0x3000u;
    st.gpr[5] = 4u;
    CHECK(exec1(enc_x(3, 4, 5, 439u)) && st.gpr[4] == 0x3004u, "P86 STHUX updates base");
    st.gpr[4] = 0x3000u;
    CHECK(exec1(enc_x(10, 4, 5, 311u)) && st.gpr[10] == 0xFFF0ULL && st.gpr[4] == 0x3004u,
          "P86 LHZUX zero-extends and updates base");
    st.gpr[4] = 0x3000u;
    CHECK(exec1(enc_x(11, 4, 5, 375u)) && static_cast<int64_t>(st.gpr[11]) == -16LL && st.gpr[4] == 0x3004u,
          "P86 LHAUX sign-extends and updates base");

    // STBUX / LBZUX
    st.gpr[3] = 0xABULL;
    st.gpr[4] = 0x4000u;
    st.gpr[5] = 3u;
    CHECK(exec1(enc_x(3, 4, 5, 247u)) && st.gpr[4] == 0x4003u, "P86 STBUX updates base");
    st.gpr[4] = 0x4000u;
    CHECK(exec1(enc_x(12, 4, 5, 119u)) && st.gpr[12] == 0xABULL && st.gpr[4] == 0x4003u,
          "P86 LBZUX zero-extends and updates base");
}

static void test_phase87_lv2_timer_and_lwmutex() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState st{};

    // Timer create / get_information / stop / destroy
    st.gpr[3] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 70u) == 0, "P87 SYS_TIMER_CREATE ok");
    const uint32_t tid = read_be32(mem.data() + 0x100u);
    CHECK(tid != 0u, "P87 timer id non-zero");

    st.gpr[3] = tid;
    st.gpr[4] = 0x200u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 72u) == 0, "P87 SYS_TIMER_GET_INFORMATION ok");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 74u) == 0, "P87 SYS_TIMER_STOP ok");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 71u) == 0, "P87 SYS_TIMER_DESTROY ok");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 71u) != 0, "P87 double timer destroy returns ESRCH");

    // LwMutex create (recursive) / lock / recursive lock / unlock / unlock / destroy
    write_be32(mem.data() + 0x304u, 0x10u); // SYS_SYNC_RECURSIVE
    st.gpr[3] = 0x380u;
    st.gpr[5] = 0x300u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 95u) == 0, "P87 SYS_LWMUTEX_CREATE recursive ok");
    const uint32_t mid = read_be32(mem.data() + 0x380u);
    st.gpr[3] = mid;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 97u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 98u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 99u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 99u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 99u) != 0,
          "P87 lwmutex recursive lock/trylock/unlock/extra-unlock error ok");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 96u) == 0, "P87 SYS_LWMUTEX_DESTROY ok");

    // Non-recursive lwmutex rejects second lock with EDEADLK and trylock with EBUSY
    write_be32(mem.data() + 0x404u, 0x20u);
    st.gpr[3] = 0x480u;
    st.gpr[5] = 0x400u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 95u) == 0, "P87 non-recursive lwmutex create ok");
    st.gpr[3] = read_be32(mem.data() + 0x480u);
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 97u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 98u) != 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 97u) != 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 99u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 96u) == 0,
          "P87 non-recursive lwmutex rejects re-lock and cleans up");
}

static void test_phase88_hle_spurs_sync_fs_prx() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    bool ok = false;

    CHECK(reg.RegisteredCount() >= 65u, "P88 HLE registry has >= 65 NIDs");

    // Stateful cellSpurs lifecycle
    CHECK(reg.Invoke("cellSpurs", 0x82275C1Cu, 0, 0, 0, 0, ok) != 0 && ok,
          "P88 cellSpursCreateTaskset fails before Initialize");
    CHECK(reg.Invoke("cellSpurs", 0xACFC8DBCu, 0, 0, 0, 0, ok) == 0 && ok,
          "P88 cellSpursInitialize ok");
    CHECK(reg.Invoke("cellSpurs", 0xACFC8DBCu, 0, 0, 0, 0, ok) != 0 && ok,
          "P88 double cellSpursInitialize returns BUSY");
    CHECK(reg.Invoke("cellSpurs", 0x82275C1Cu, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellSpurs", 0x9F72ADD3u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellSpurs", 0xCA4C4600u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellSpurs", 0xCA4C4600u, 0, 0, 0, 0, ok) != 0,
          "P88 cellSpurs taskset/finalize/double-finalize lifecycle ok");

    // cellSync, extended cellFs, sysPrxForUser lwmutex
    CHECK(reg.FindSymbolName("cellSync", 0xA9072DEEu) == "cellSyncMutexInitialize" &&
              reg.FindSymbolName("cellSync", 0x07254FDAu) == "cellSyncBarrierInitialize",
          "P88 cellSync NIDs registered");
    CHECK(reg.FindSymbolName("cellFs", 0xA397D042u) == "cellFsLseek" &&
              reg.FindSymbolName("cellFs", 0xEF3EFA34u) == "cellFsFstat" &&
              reg.FindSymbolName("cellFs", 0x7F4677A8u) == "cellFsUnlink" &&
              reg.FindSymbolName("cellFs", 0xBA901FE6u) == "cellFsMkdir",
          "P88 extended cellFs NIDs registered");
    CHECK(reg.FindSymbolName("sysPrxForUser", 0x2F85C0EFu) == "sys_lwmutex_create" &&
              reg.FindSymbolName("sysPrxForUser", 0x1BC200F4u) == "sys_lwmutex_unlock",
          "P88 sysPrxForUser lwmutex NIDs registered");
}

static void test_phase89_rsx_stencil_and_blend_color() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    RsxDrawCall dc{};
    cp.SetDrawCallback([&](const RsxDrawCall& d) { dc = d; });

    cp.ProcessMethod(NV4097_SET_STENCIL_TEST_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_STENCIL_MASK, 0x7Fu);
    cp.ProcessMethod(NV4097_SET_STENCIL_FUNC_REF, 0x42u);
    cp.ProcessMethod(NV4097_SET_STENCIL_FUNC_MASK, 0xFEu);
    cp.ProcessMethod(NV4097_SET_STENCIL_OP_FAIL, 0x1E01u);  // GL_REPLACE
    cp.ProcessMethod(NV4097_SET_STENCIL_OP_ZFAIL, 0x1E02u); // GL_INCR
    cp.ProcessMethod(NV4097_SET_STENCIL_OP_ZPASS, 0x1E03u); // GL_DECR
    cp.ProcessMethod(NV4097_SET_BLEND_COLOR, 0x11223344u);
    cp.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u);

    CHECK(cp.UnhandledMethods().empty(), "P89 NV4097 stencil/blend_color methods handled");
    CHECK(dc.stencil_mask == 0x7Fu && dc.stencil_func_ref == 0x42u && dc.stencil_func_mask == 0xFEu,
          "P89 stencil mask/ref/func_mask propagated");
    CHECK(dc.stencil_op_fail == 0x1E01u && dc.stencil_op_zfail == 0x1E02u && dc.stencil_op_zpass == 0x1E03u,
          "P89 stencil ops propagated");
    CHECK(dc.blend_color == 0x11223344u, "P89 blend_color propagated on DRAW_ARRAYS");

    dc = RsxDrawCall{};
    cp.ProcessMethod(NV4097_DRAW_INDEX_ARRAY, (5u << 24) | 4u);
    CHECK(dc.indexed && dc.blend_color == 0x11223344u && dc.stencil_op_zpass == 0x1E03u,
          "P89 stencil/blend_color propagated on DRAW_INDEX_ARRAY");
}

static void test_phase91_ppu_mulhd_adde_subfe() {
    auto enc_xo = [](uint32_t rd, uint32_t ra, uint32_t rb, uint32_t xo, uint32_t rc) {
        return (31u << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (xo << 1) | rc;
    };
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };

    // MULHD: (-2) * (1 << 63) = +(1 << 64) -> high 64 bits == +1
    st.gpr[3] = static_cast<uint64_t>(-2LL);
    st.gpr[4] = 0x8000000000000000ULL;
    CHECK(exec1(enc_xo(5, 3, 4, 73u, 1u)) && st.gpr[5] == 1ULL, "P91 MULHD signed high 64 bits == 1");
    CHECK(((st.cr >> 28) & 0xFu) == 0x4u, "P91 MULHD. sets CR0 GT");

    // ADDE: 0xFFFFFFFFFFFFFFFF + 1 + CA(0) = 0 with CA=1
    st.gpr[3] = 0xFFFFFFFFFFFFFFFFULL;
    st.gpr[4] = 1ULL;
    st.xer = 0u;
    CHECK(exec1(enc_xo(5, 3, 4, 138u, 1u)) && st.gpr[5] == 0ULL && (st.xer & 0x20000000u) != 0,
          "P91 ADDE wraps and sets XER[CA]");

    // ADDE with CA(1): 10 + 20 + 1 = 31, CA=0
    st.gpr[3] = 10ULL;
    st.gpr[4] = 20ULL;
    st.xer = 0x20000000u;
    CHECK(exec1(enc_xo(5, 3, 4, 138u, 0u)) && st.gpr[5] == 31ULL && (st.xer & 0x20000000u) == 0,
          "P91 ADDE adds CA and clears CA");

    // SUBFE: ~5 + 10 + CA(1) = 5, CA=1
    st.gpr[3] = 5ULL;
    st.gpr[4] = 10ULL;
    st.xer = 0x20000000u;
    CHECK(exec1(enc_xo(5, 3, 4, 136u, 0u)) && st.gpr[5] == 5ULL && (st.xer & 0x20000000u) != 0,
          "P91 SUBFE computes ~a + b + CA");
}

static void test_phase92_pipeline_key_stencil() {
    using namespace rpcs3_wasm::rsx;
    RsxDrawCall dc1{};
    const uint64_t h0 = PipelineKey::FromDrawCall(dc1).ComputeHash();
    RsxDrawCall dc2 = dc1;
    dc2.stencil_mask = 0x0Fu;
    CHECK(PipelineKey::FromDrawCall(dc2).ComputeHash() != h0, "P92 PipelineKey hash changes with stencil_mask");
    RsxDrawCall dc3 = dc1;
    dc3.stencil_op_zpass = 0x1E01u;
    CHECK(PipelineKey::FromDrawCall(dc3).ComputeHash() != h0, "P92 PipelineKey hash changes with stencil_op_zpass");
    RsxDrawCall dc4 = dc1;
    dc4.stencil_func_mask = 0x55u;
    CHECK(PipelineKey::FromDrawCall(dc4).ComputeHash() != h0, "P92 PipelineKey hash changes with stencil_func_mask");
}

static void test_phase93_hle_dialogs_cache_gcm() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    bool ok = false;
    CHECK(reg.RegisteredCount() >= 75u, "P93 HLE registry has >= 75 NIDs");

    CHECK(reg.Invoke("cellMsgDialog", 0x3E22CB4Bu, 0, 0, 0, 0, ok) == 0 && ok, "P93 cellMsgDialogOpen2 ok");
    CHECK(reg.Invoke("cellMsgDialog", 0x3E22CB4Bu, 0, 0, 0, 0, ok) != 0 && ok, "P93 double cellMsgDialogOpen2 returns BUSY");
    CHECK(reg.Invoke("cellMsgDialog", 0x62B0F803u, 0, 0, 0, 0, ok) == 0 && ok, "P93 cellMsgDialogClose ok");
    CHECK(reg.Invoke("cellMsgDialog", 0x3E22CB4Bu, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellMsgDialog", 0x4C041A90u, 0, 0, 0, 0, ok) == 0,
          "P93 cellMsgDialog reopen + abort ok");

    CHECK(reg.FindSymbolName("cellOskDialog", 0x76D455C8u) == "cellOskDialogLoadAsync" &&
              reg.FindSymbolName("cellSysCache", 0x1E7B1C9Cu) == "cellSysCacheMount" &&
              reg.FindSymbolName("cellGcmSys", 0xE315A0B2u) == "cellGcmGetConfiguration" &&
              reg.FindSymbolName("cellGcmSys", 0x99D397EAu) == "cellGcmFlush",
          "P93 dialog/cache/gcm NIDs registered");
}

static void test_phase94_elf_prx_hardening() {
    PpuInterpreter ppu(0x20000u);
    std::vector<uint8_t> mem(0x20000u, 0);
    PrxLoader loader;

    // Truncated ELF64 header
    const uint8_t tiny[8] = {0x7F, 'E', 'L', 'F', 2, 2, 1, 0};
    auto r1 = Elf64Loader::LoadIntoPpu(ppu, tiny, sizeof(tiny));
    CHECK(!r1.success, "P94 truncated ELF64 rejected");

    // Truncated encrypted SCE\0 buffer (<64B) rejected explicitly in both loaders
    const uint8_t sce[4] = {'S', 'C', 'E', '\0'};
    auto r2 = Elf64Loader::LoadIntoPpu(ppu, sce, sizeof(sce));
    CHECK(!r2.success && r2.is_encrypted_self, "P94 4-byte SCE\\0 rejected by Elf64Loader");
    auto r3 = loader.LoadModule(mem.data(), uint32_t(mem.size()), 0x10000u, sce, sizeof(sce), "t.sprx");
    CHECK(!r3.success && r3.is_encrypted_self, "P94 4-byte SCE\\0 rejected by PrxLoader");

    // Invalid magic rejected
    const uint8_t junk[64] = {'B', 'A', 'D', '!'};
    auto r4 = Elf64Loader::LoadIntoPpu(ppu, junk, sizeof(junk));
    CHECK(!r4.success && !r4.is_encrypted_self, "P94 non-ELF magic rejected");
}

static void test_phase101_ppu_fp_and_int_ls() {
    auto enc_x = [](uint32_t op, uint32_t rd, uint32_t ra, uint32_t rb, uint32_t xo) {
        return (op << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (xo << 1);
    };
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };

    // LFIWAX / STFIWX
    ppu.WriteBe32(0x2000u, 0xFFFFFF9Cu); // -100
    st.gpr[4] = 0x2000u;
    st.gpr[5] = 0u;
    CHECK(exec1(enc_x(31u, 3, 4, 5, 855u)), "P101 LFIWAX exec");
    uint64_t raw = 0;
    std::memcpy(&raw, &st.fpr[3], sizeof(raw));
    CHECK(static_cast<int64_t>(raw) == -100LL, "P101 LFIWAX sign-extends int32 into FPR");
    st.gpr[4] = 0x2010u;
    uint32_t stored = 0;
    CHECK(exec1(enc_x(31u, 3, 4, 5, 983u)) && ppu.ReadBe32(0x2010u, stored) && stored == 0xFFFFFF9Cu,
          "P101 STFIWX stores low 32 bits BE");

    // FCPSGN
    st.fpr[1] = -2.0;
    st.fpr[2] = 7.5;
    CHECK(exec1(enc_x(63u, 3, 1, 2, 8u)) && st.fpr[3] == -7.5, "P101 FCPSGN copies sign");

    // FRIN / FRIZ / FRIP / FRIM
    st.fpr[2] = 2.5;
    CHECK(exec1(enc_x(63u, 3, 0, 2, 392u)) && st.fpr[3] == 3.0, "P101 FRIN rounds ties away from zero");
    st.fpr[2] = -2.7;
    CHECK(exec1(enc_x(63u, 3, 0, 2, 424u)) && st.fpr[3] == -2.0, "P101 FRIZ truncates toward zero");
    CHECK(exec1(enc_x(63u, 3, 0, 2, 456u)) && st.fpr[3] == -2.0, "P101 FRIP ceils toward +inf");
    CHECK(exec1(enc_x(63u, 3, 0, 2, 488u)) && st.fpr[3] == -3.0, "P101 FRIM floors toward -inf");
}

static void test_phase102_lv2_rwlock_and_event_flag() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState st{};

    // Event flag create / set / wait(AND+CLEAR_PAT) / get / clear / cancel / destroy
    st.gpr[3] = 0x100u;
    st.gpr[5] = 0x01ULL;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 81u) == 0, "P102 SYS_EVENT_FLAG_CREATE ok");
    const uint32_t efid = read_be32(mem.data() + 0x100u);
    st.gpr[3] = efid; st.gpr[4] = 0x04ULL;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 85u) == 0, "P102 SYS_EVENT_FLAG_SET ok");
    st.gpr[3] = efid; st.gpr[4] = 0x05ULL; st.gpr[5] = 0x21u; st.gpr[6] = 0x120u; // AND + CLEAR_PAT
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 84u) == 0 &&
              read_be64(mem.data() + 0x120u) == 0x05ULL,
          "P102 SYS_EVENT_FLAG_TRYWAIT AND+CLEAR_PAT ok");
    st.gpr[3] = efid; st.gpr[4] = 0x130u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 88u) == 0 &&
              read_be64(mem.data() + 0x130u) == 0ULL,
          "P102 SYS_EVENT_FLAG_GET sees cleared pattern");
    st.gpr[3] = efid;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 87u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 84u) != 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 82u) == 0,
          "P102 event flag cancel + wait error + destroy ok");

    // RWLock create / multiple readers / reject writer / runlock / wlock / reject reader / wunlock / destroy
    st.gpr[3] = 0x200u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 120u) == 0, "P102 SYS_RWLOCK_CREATE ok");
    const uint32_t rwid = read_be32(mem.data() + 0x200u);
    st.gpr[3] = rwid;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 122u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 123u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 126u) != 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 124u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 124u) == 0,
          "P102 rwlock shared readers block writer");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 125u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 123u) != 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 127u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 121u) == 0,
          "P102 rwlock exclusive writer blocks reader and cleans up");
}

static void test_phase103_hle_100_nids() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    CHECK(reg.RegisteredCount() >= 100u, "P103 HLE registry reached >= 100 NIDs");
    CHECK(reg.FindSymbolName("cellVdec", 0xB6BBCD5Du) == "cellVdecOpen" &&
              reg.FindSymbolName("cellAdec", 0xD00A6988u) == "cellAdecOpen" &&
              reg.FindSymbolName("cellRudp", 0x7C2F751Bu) == "cellRudpInit" &&
              reg.FindSymbolName("cellHttp", 0xE7102E38u) == "cellHttpInit" &&
              reg.FindSymbolName("cellSsl", 0xFB02C9D2u) == "cellSslInit",
          "P103 cellVdec/cellAdec/cellRudp/cellHttp/cellSsl NIDs registered");
}

static void test_phase104_rsx_depth_bounds_and_two_sided_stencil() {
    using namespace rpcs3_wasm::rsx;
    RsxCommandProcessor cp;
    RsxDrawCall dc{};
    cp.SetDrawCallback([&](const RsxDrawCall& d) { dc = d; });
    cp.ProcessMethod(NV4097_SET_DEPTH_BOUNDS_TEST_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_DEPTH_BOUNDS_MIN, 0x3E4CCCCDu);
    cp.ProcessMethod(NV4097_SET_DEPTH_BOUNDS_MAX, 0x3F666666u);
    cp.ProcessMethod(NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE, 1u);
    cp.ProcessMethod(NV4097_SET_BACK_STENCIL_FUNC, 0x0203u);
    cp.ProcessMethod(NV4097_SET_BACK_STENCIL_MASK, 0x3Fu);
    cp.ProcessMethod(NV4097_SET_LINE_WIDTH, 0x10u);
    cp.ProcessMethod(NV4097_SET_POINT_SIZE, 0x40400000u);
    cp.ProcessMethod(NV4097_DRAW_ARRAYS, (2u << 24) | 0u);
    CHECK(cp.UnhandledMethods().empty(), "P104 new NV4097 methods handled");
    CHECK(dc.depth_bounds_test && dc.two_sided_stencil &&
              dc.back_stencil_func == 0x0203u && dc.back_stencil_mask == 0x3Fu &&
              dc.line_width == 0x10u && dc.point_size == 0x40400000u,
          "P104 depth bounds, two-sided stencil, line width, point size propagated");
}

static void test_phase106_ppu_mftb_vrsave_sync() {
    auto enc_spr = [](uint32_t rd, uint32_t spr, uint32_t xo) {
        const uint32_t lo = spr & 0x1Fu;
        const uint32_t hi = (spr >> 5) & 0x1Fu;
        return (31u << 26) | (rd << 21) | (lo << 16) | (hi << 11) | (xo << 1);
    };
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };

    // MTSPR / MFSPR VRSAVE (SPR 256)
    st.gpr[3] = 0xF0000000ULL;
    CHECK(exec1(enc_spr(3, 256u, 467u)) && st.vrsave == 0xF0000000u, "P106 MTSPR VRSAVE ok");
    CHECK(exec1(enc_spr(4, 256u, 339u)) && st.gpr[4] == 0xF0000000ULL, "P106 MFSPR VRSAVE ok");

    // MFTB (xo=371, tbr=268/269) & MFSPR TBL/TBU (executed_instructions increments after each Step)
    st.executed_instructions = 0x0000000200001234ULL;
    CHECK(exec1(enc_spr(5, 268u, 371u)) && st.gpr[5] == 0x0000000200001234ULL, "P106 MFTB TBL ok");
    CHECK(exec1(enc_spr(6, 269u, 371u)) && st.gpr[6] == 0x2ULL, "P106 MFTB TBU ok");
    CHECK(exec1(enc_spr(7, 268u, 339u)) && st.gpr[7] == 0x0000000200001236ULL, "P106 MFSPR TBL ok");

    // SYNC (xo=598) and EIEIO (xo=854)
    CHECK(exec1((31u << 26) | (598u << 1)), "P106 SYNC ok");
    CHECK(exec1((31u << 26) | (854u << 1)), "P106 EIEIO ok");
}

static void test_phase107_lv2_time_and_prx() {
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState st{};

    const int64_t t1 = lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 144u);
    CHECK(t1 >= 0, "P107 SYS_TIME_GET_SYSTEM_TIME returns non-negative microseconds");

    // PRX module lifecycle stubs
    const int64_t mod_id = lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 480u); // load
    CHECK(mod_id > 0, "P107 SYS_PRX_LOAD_MODULE returns valid handle");
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 481u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 482u) == 0 &&
              lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 483u) == 0,
          "P107 SYS_PRX start/stop/unload ok");
    st.gpr[4] = 0x100u;
    CHECK(lv2.HandleSyscall(st, mem.data(), uint32_t(mem.size()), 462u) == 0,
          "P107 SYS_PRX_GET_MODULE_LIST ok");
}

static void test_phase108_hle_130_nids_and_trophy() {
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    bool ok = false;
    CHECK(reg.RegisteredCount() >= 130u, "P108 HLE registry reached >= 130 NIDs");
    CHECK(reg.FindSymbolName("cellCamera", 0xBF47C5DDu) == "cellCameraInit" &&
              reg.FindSymbolName("cellGem", 0x7B594B0Au) == "cellGemInit" &&
              reg.FindSymbolName("cellL10n", 0x0F6E7B01u) == "UTF8toUCS2" &&
              reg.FindSymbolName("cellMusic", 0x7A9C3F10u) == "cellMusicInitialize" &&
              reg.FindSymbolName("cellGcmSys", 0xBD100DBCu) == "cellGcmBindTile",
          "P108 cellCamera/cellGem/cellL10n/cellMusic/cellGcmBindTile registered");

    // Stateful sceNpTrophy lifecycle
    CHECK(reg.Invoke("sceNpTrophy", 0x8CEEDD21u, 0, 0, 0, 0, ok) != 0 && ok,
          "P108 sceNpTrophyUnlockTrophy fails before Init");
    CHECK(reg.Invoke("sceNpTrophy", 0x370136FEu, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("sceNpTrophy", 0x8CEEDD21u, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("sceNpTrophy", 0xA7911A9Au, 0, 0, 0, 0, ok) == 0,
          "P108 sceNpTrophy init/unlock/term ok");
}

static void test_phase109_rsx_pipeline_key_and_deswizzle() {
    using namespace rpcs3_wasm::rsx;
    RsxDrawCall dc1{};
    const uint64_t h0 = PipelineKey::FromDrawCall(dc1).ComputeHash();
    RsxDrawCall dc2 = dc1; dc2.depth_bounds_test = true;
    CHECK(PipelineKey::FromDrawCall(dc2).ComputeHash() != h0, "P109 PipelineKey hashes depth_bounds_test");
    RsxDrawCall dc3 = dc1; dc3.two_sided_stencil = true;
    CHECK(PipelineKey::FromDrawCall(dc3).ComputeHash() != h0, "P109 PipelineKey hashes two_sided_stencil");
    RsxDrawCall dc4 = dc1; dc4.blend_color = 0xAABBCCDDu;
    CHECK(PipelineKey::FromDrawCall(dc4).ComputeHash() != h0, "P109 PipelineKey hashes blend_color");

    // Morton Z-order 2x2 deswizzle: swizzled order is (0,0), (1,0), (0,1), (1,1)
    const uint8_t swiz[16] = {
        1, 0, 0, 255,   // (0,0)
        2, 0, 0, 255,   // (1,0)
        3, 0, 0, 255,   // (0,1)
        4, 0, 0, 255    // (1,1)
    };
    uint8_t out[16] = {};
    CHECK(RsxTextureManager::DeswizzleRgba8(swiz, out, 2u, 2u) &&
              out[0] == 1 && out[4] == 2 && out[8] == 3 && out[12] == 4,
          "P109 DeswizzleRgba8 decodes 2x2 Morton order");
    CHECK(!RsxTextureManager::DeswizzleRgba8(swiz, out, 3u, 2u),
          "P109 DeswizzleRgba8 rejects non-power-of-2 dimensions");

    const uint8_t argb[4] = {0xAA, 0x11, 0x22, 0x33};
    uint8_t rgba[4] = {};
    RsxTextureManager::ConvertArgbToRgba8(argb, rgba, 1u);
    CHECK(rgba[0] == 0x11 && rgba[1] == 0x22 && rgba[2] == 0x33 && rgba[3] == 0xAA,
          "P109 ConvertArgbToRgba8 swaps ARGB -> RGBA");
}

static void test_phase111_dxt1_pvr_reservation_timer_gcm() {
    using namespace rpcs3_wasm::rsx;

    // 1. DXT1 4-color opaque block (c0=0xF800 red > c1=0x001F blue)
    const uint8_t dxt1_opaque[8] = {
        0x00, 0xF8, // c0 = pure red
        0x1F, 0x00, // c1 = pure blue
        0xE4, 0x00, 0x00, 0x00 // row0 indices: 0, 1, 2, 3
    };
    uint8_t out[4 * 4 * 4] = {};
    CHECK(RsxTextureManager::DecodeDxt1ToRgba8(dxt1_opaque, out, 4u, 4u), "P111 DXT1 opaque decode ok");
    CHECK(out[0] == 255u && out[2] == 0u && out[3] == 255u, "P111 DXT1 idx 0 == red");
    CHECK(out[4] == 0u && out[6] == 255u && out[7] == 255u, "P111 DXT1 idx 1 == blue");
    CHECK(out[12] < 100u && out[14] > 150u && out[15] == 255u, "P111 DXT1 idx 3 interpolated opaque");

    // 2. DXT1 3-color + transparent block (c0 <= c1 -> idx 3 has alpha=0)
    const uint8_t dxt1_alpha[8] = {
        0x00, 0x00, 0xFF, 0xFF, 0xC0, 0x00, 0x00, 0x00 // px(3,0) = idx 3
    };
    CHECK(RsxTextureManager::DecodeDxt1ToRgba8(dxt1_alpha, out, 4u, 4u) && out[15] == 0u,
          "P111 DXT1 1-bit alpha idx 3 is transparent");

    // 3. PPU MFSPR PVR (287) + 128-byte cache-line LWARX/STWCX.
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };
    const uint32_t mfspr_pvr = (31u << 26) | (3u << 21) | ((287u & 0x1Fu) << 16) | (((287u >> 5) & 0x1Fu) << 11) | (339u << 1);
    CHECK(exec1(mfspr_pvr) && st.gpr[3] == 0x00700501ULL, "P111 MFSPR PVR == Cell BE 0x00700501");

    ppu.WriteBe32(0x1000u, 0x12345678u);
    st.gpr[4] = 0x1000u;
    st.gpr[5] = 0u;
    const uint32_t lwarx = (31u << 26) | (6u << 21) | (4u << 16) | (5u << 11) | (20u << 1);
    CHECK(exec1(lwarx) && st.reservation_valid && st.reservation_addr == 0x1000u, "P111 LWARX reserves 128B line");
    st.gpr[4] = 0x1004u; // same 128-byte line
    st.gpr[6] = 0xCAFEBABEu;
    const uint32_t stwcx = (31u << 26) | (6u << 21) | (4u << 16) | (5u << 11) | (150u << 1) | 1u;
    CHECK(exec1(stwcx) && ((st.cr >> 28) & 0x2u) != 0u, "P111 STWCX. succeeds within same 128B granule");

    // 4. LV2 timer start/connect/disconnect & event port disconnect
    Lv2Bridge lv2;
    std::vector<uint8_t> mem(0x10000u, 0);
    PpuState lst{};
    lst.gpr[3] = 0x100u;
    CHECK(lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 70u) == 0, "P111 timer create");
    lst.gpr[3] = read_be32(mem.data() + 0x100u);
    lst.gpr[4] = 1000u; lst.gpr[5] = 16667u;
    CHECK(lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 73u) == 0 &&
              lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 75u) == 0 &&
              lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 76u) == 0 &&
              lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 71u) == 0,
          "P111 timer start/connect/disconnect/destroy ok");

    lst.gpr[3] = 0x200u;
    CHECK(lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 138u) == 0, "P111 event port create");
    lst.gpr[3] = read_be32(mem.data() + 0x200u);
    CHECK(lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 135u) == 0 &&
              lv2.HandleSyscall(lst, mem.data(), uint32_t(mem.size()), 139u) == 0,
          "P111 event port disconnect/destroy ok");

    // 5. Stateful cellGcmSys tile/zcull/label tables
    HleModuleRegistry reg;
    reg.RegisterCoreModules();
    bool ok = false;
    CHECK(reg.Invoke("cellGcmSys", 0xBD100DBCu, 0, 0, 0, 0, ok) != 0, "P111 cellGcmBindTile fails before SetTileInfo");
    CHECK(reg.Invoke("cellGcmSys", 0x4524CCCDu, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellGcmSys", 0xBD100DBCu, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellGcmSys", 0x4524CCCDu, 15, 0, 0, 0, ok) != 0,
          "P111 cellGcmSys tile bounds (0..14) enforced");
    CHECK(reg.Invoke("cellGcmSys", 0xD34A420Du, 0, 0, 0, 0, ok) == 0 &&
              reg.Invoke("cellGcmSys", 0xD34A420Du, 8, 0, 0, 0, ok) != 0,
          "P111 cellGcmSys zcull bounds (0..7) enforced");
    CHECK(reg.Invoke("cellGcmSys", 0xF80196C1u, 1, 0, 0, 0, ok) == 0x40000010LL &&
              reg.Invoke("cellGcmSys", 0xF80196C1u, 256, 0, 0, 0, ok) == 0,
          "P111 cellGcmGetLabelAddress returns deterministic label EA");
}

static void test_phase116_dxt23_dxt45_and_atomic_res() {
    using namespace rpcs3_wasm::rsx;

    // 1. DXT2/3 (BC2) explicit 4-bit alpha + RGB565 endpoints
    uint8_t dxt3[16] = {};
    // Row 0 alpha nibbles: px0=0x0 (0), px1=0xF (255), px2=0x8 (136), px3=0x4 (68)
    dxt3[0] = 0xF0;
    dxt3[1] = 0x48;
    // Color endpoints: c0=red (0xF800), c1=blue (0x001F), row0 indices: 0,1,2,3
    dxt3[8] = 0x00; dxt3[9] = 0xF8;
    dxt3[10] = 0x1F; dxt3[11] = 0x00;
    dxt3[12] = 0xE4;
    uint8_t out[4 * 4 * 4] = {};
    CHECK(RsxTextureManager::DecodeDxt23ToRgba8(dxt3, out, 4u, 4u), "P116 DXT2/3 decode ok");
    CHECK(out[0] == 255u && out[2] == 0u && out[3] == 0u, "P116 DXT2/3 px0 red with alpha=0");
    CHECK(out[4] == 0u && out[6] == 255u && out[7] == 255u, "P116 DXT2/3 px1 blue with alpha=255");
    CHECK(out[11] == 0x88u && out[15] == 0x44u, "P116 DXT2/3 px2/px3 explicit 4-bit alpha expanded");

    // 2. DXT4/5 (BC3) interpolated 3-bit alpha (a0=200 > a1=60)
    uint8_t dxt5[16] = {};
    dxt5[0] = 200u; dxt5[1] = 60u;
    // px0=idx0(200), px1=idx1(60), px2=idx2(180)
    dxt5[2] = 0u | (1u << 3) | (2u << 6);
    dxt5[8] = 0x00; dxt5[9] = 0xF8;
    dxt5[10] = 0x1F; dxt5[11] = 0x00;
    CHECK(RsxTextureManager::DecodeDxt45ToRgba8(dxt5, out, 4u, 4u), "P116 DXT4/5 decode ok");
    CHECK(out[3] == 200u && out[7] == 60u && out[11] == 180u, "P116 DXT4/5 interpolated alpha exact");

    // 3. DXT4/5 6-entry mode (a0 <= a1: idx6=0, idx7=255)
    uint8_t dxt5_6[16] = {};
    dxt5_6[0] = 40u; dxt5_6[1] = 200u;
    dxt5_6[2] = 6u | (7u << 3);
    CHECK(RsxTextureManager::DecodeDxt45ToRgba8(dxt5_6, out, 4u, 4u) &&
              out[3] == 0u && out[7] == 255u,
          "P116 DXT4/5 a0<=a1 mode idx6=0 idx7=255");

    // 4. Cross-thread 128B cache-line reservation epoch invalidation
    PpuInterpreter ppu(0x20000u);
    ppu.Reset();
    auto& st = ppu.State();
    auto exec1 = [&](uint32_t insn) {
        ppu.WriteBe32(0x100u, insn);
        st.cia = 0x100u;
        return ppu.Step();
    };
    ppu.WriteBe32(0x2000u, 0x11111111u);
    st.gpr[4] = 0x2000u;
    st.gpr[5] = 0u;
    const uint32_t lwarx = (31u << 26) | (6u << 21) | (4u << 16) | (5u << 11) | (20u << 1);
    const uint32_t stwcx = (31u << 26) | (6u << 21) | (4u << 16) | (5u << 11) | (150u << 1) | 1u;

    CHECK(exec1(lwarx), "P116 LWARX before invalidation");
    PpuInterpreter::InvalidateReservationLine(0x2040u); // same 128-byte line as 0x2000
    st.gpr[6] = 0x22222222u;
    CHECK(exec1(stwcx) && ((st.cr >> 28) & 0x2u) == 0u,
          "P116 STWCX. fails when competing thread invalidates same 128B line");

    uint32_t val = 0;
    CHECK(ppu.ReadBe32(0x2000u, val) && val == 0x11111111u,
          "P116 failed STWCX. does not overwrite memory");

    CHECK(exec1(lwarx) && exec1(stwcx) && ((st.cr >> 28) & 0x2u) != 0u,
          "P116 uncontended LWARX/STWCX. succeeds");
}

static void test_phase121_spu_dec_sigmode_and_rsx_mips() {
    // 1. SPU signal notification overwrite vs OR mode
    {
        SpuInterpreter spu;
        spu.SetSignal1Mode(false); // overwrite
        spu.WriteSignal1(0x0000000Au);
        spu.WriteSignal1(0x00000005u);
        CHECK(spu.State().sig_notify1 == 0x00000005u, "P121 SPU signal1 overwrite mode");
        CHECK((spu.State().event_status & (1u << 10)) != 0u, "P121 SPU signal1 sets event bit 10");

        spu.SetSignal2Mode(true); // OR mode
        spu.WriteSignal2(0x000000A0u);
        spu.WriteSignal2(0x00000005u);
        CHECK(spu.State().sig_notify2 == 0x000000A5u, "P121 SPU signal2 OR mode accumulates bits");
        CHECK((spu.State().event_status & (1u << 9)) != 0u, "P121 SPU signal2 sets event bit 9");
    }

    // 2. SPU decrementer ticks on Step() and raises SPU_EVENT_TM (bit 5) on underflow
    {
        SpuInterpreter spu;
        // WRCH op=0x10D, channel=7 (SPU_WrDec), rt=1
        const uint32_t wrch_dec = (0x10Du << 21) | (7u << 7) | 1u;
        // WRCH op=0x10D, channel=23 (MFC_WrTagUpdate), rt=2
        const uint32_t wrch_tag_upd = (0x10Du << 21) | (23u << 7) | 2u;
        // NOP (LNOP 0x001u << 21)
        const uint32_t nop = (0x001u << 21);
        spu.WriteLsBe32(0x00, wrch_dec);
        spu.WriteLsBe32(0x04, nop);
        spu.WriteLsBe32(0x08, nop);
        spu.WriteLsBe32(0x0C, wrch_tag_upd);
        spu.State().gpr[1].u32[0] = 1u; // decrements: 1->0 (step1), 0->0xFFFFFFFF + event (step2)
        spu.State().gpr[2].u32[0] = 0u; // immediate MFC_TAG_UPDATE_EVENT
        spu.State().pc = 0u;

        CHECK(spu.Step(), "P121 SPU WRCH SPU_WrDec");
        CHECK(spu.State().decrementer_running && spu.State().decrementer == 1u, "P121 SPU dec loaded as 1 without burning write cycle");
        CHECK(spu.Step(), "P121 SPU NOP ticks dec 1->0");
        CHECK(spu.State().decrementer == 0u, "P121 SPU dec ticked to 0");
        CHECK((spu.State().event_status & (1u << 5)) == 0u, "P121 SPU dec event not yet set at 0");
        CHECK(spu.Step(), "P121 SPU NOP underflows decrementer");
        CHECK((spu.State().event_status & (1u << 5)) != 0u, "P121 SPU dec event bit 5 raised on underflow");
        CHECK(spu.State().decrementer == 0xFFFFFFFFu, "P121 SPU dec wraps to 0xFFFFFFFF");

        CHECK(spu.Step(), "P121 SPU WRCH MFC_WrTagUpdate immediate");
        CHECK((spu.State().event_status & 0x0001u) != 0u, "P121 MFC_TAG_UPDATE_EVENT set on immediate update");
    }

    // 3. RSX DecodeToRgba8 (R5G6B5, B8, G8B8, A8R8G8B8 swizzled) & GenerateMipLevelRgba8
    {
        // R5G6B5 pure red (0xF800 BE)
        const uint8_t r565[2] = {0xF8u, 0x00u};
        uint8_t rgba[4] = {};
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::R5G6B5, r565, rgba, 1, 1),
              "P121 DecodeToRgba8 R5G6B5 ok");
        CHECK(rgba[0] == 255u && rgba[1] == 0u && rgba[2] == 0u && rgba[3] == 255u,
              "P121 R5G6B5 pure red decoded accurately");

        // B8 grayscale
        const uint8_t b8[1] = {0x80u};
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::B8, b8, rgba, 1, 1) &&
              rgba[0] == 0x80u && rgba[1] == 0x80u && rgba[2] == 0x80u && rgba[3] == 255u,
              "P121 B8 decoded accurately");

        // G8B8
        const uint8_t gb8[2] = {0x33u, 0x77u};
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::G8B8, gb8, rgba, 1, 1) &&
              rgba[0] == 0u && rgba[1] == 0x33u && rgba[2] == 0x77u && rgba[3] == 255u,
              "P121 G8B8 decoded accurately");

        // 2x2 -> 1x1 box-filter mipmap
        const uint8_t mip_src[16] = {
            0, 100, 0, 255,
            100, 100, 0, 255,
            0, 200, 0, 255,
            100, 200, 0, 255,
        };
        uint8_t mip_dst[4] = {};
        uint32_t dw = 0, dh = 0;
        CHECK(rsx::RsxTextureManager::GenerateMipLevelRgba8(mip_src, 2, 2, mip_dst, dw, dh),
              "P121 GenerateMipLevelRgba8 2x2->1x1 ok");
        CHECK(dw == 1u && dh == 1u && mip_dst[0] == 50u && mip_dst[1] == 150u && mip_dst[2] == 0u && mip_dst[3] == 255u,
              "P121 2x2->1x1 mip average exact");
    }
}

static void test_phase130_ppu_fpscr_exceptions_and_mtfsb() {
    PpuInterpreter ppu(0x10000u);
    ppu.Reset();
    auto& st = ppu.State();

    auto exec1 = [&](uint32_t insn) {
        st.cia = 0x1000u;
        ppu.WriteBe32(0x1000u, insn);
        return ppu.Step();
    };

    // MTFSB1 crb=31 (RN bit 0 -> FPSCR LSB = 1, FE_TOWARDZERO)
    const uint32_t mtfsb1_31 = (63u << 26) | (31u << 21) | (38u << 1);
    const uint32_t mtfsb0_31 = (63u << 26) | (31u << 21) | (70u << 1);
    // MTFSFI crfd=7, imm=2 (FE_UPWARD)
    const uint32_t mtfsfi_7_2 = (63u << 26) | (7u << 23) | (2u << 12) | (134u << 1);
    // MTFSFI crfd=7, imm=0 (restore FE_TONEAREST)
    const uint32_t mtfsfi_7_0 = (63u << 26) | (7u << 23) | (0u << 12) | (134u << 1);

    CHECK(exec1(mtfsb1_31) && (st.fpscr & 0x3u) == 1u, "P130 MTFSB1 sets FPSCR RN bit");
    CHECK(exec1(mtfsb0_31) && (st.fpscr & 0x3u) == 0u, "P130 MTFSB0 clears FPSCR RN bit");
    CHECK(exec1(mtfsfi_7_2) && (st.fpscr & 0x3u) == 2u, "P130 MTFSFI crfd=7 sets RN=2");
    CHECK(exec1(mtfsfi_7_0) && (st.fpscr & 0x3u) == 0u, "P130 MTFSFI crfd=7 restores RN=0");

    // FDIV 1.0 / 0.0 -> FX | ZX, FPRF = +Inf (0x05)
    st.fpscr = 0u;
    st.fpr[1] = 1.0;
    st.fpr[2] = 0.0;
    const uint32_t fdiv_3_1_2 = (63u << 26) | (3u << 21) | (1u << 16) | (2u << 11) | (18u << 1);
    CHECK(exec1(fdiv_3_1_2), "P130 FDIV 1/0 executes");
    CHECK((st.fpscr & (0x80000000u | 0x04000000u)) == (0x80000000u | 0x04000000u),
          "P130 FDIV 1/0 sets FX|ZX");
    CHECK(((st.fpscr >> 12) & 0x1Fu) == 0x05u, "P130 FDIV 1/0 sets FPRF=+Inf");

    // FDIV 0.0 / 0.0 -> FX | VX | VXZDZ, FPRF = QNaN (0x11)
    st.fpscr = 0u;
    st.fpr[1] = 0.0;
    st.fpr[2] = 0.0;
    CHECK(exec1(fdiv_3_1_2), "P130 FDIV 0/0 executes");
    CHECK((st.fpscr & (0x80000000u | 0x20000000u | 0x00100000u)) == (0x80000000u | 0x20000000u | 0x00100000u),
          "P130 FDIV 0/0 sets FX|VX|VXZDZ");
    CHECK(((st.fpscr >> 12) & 0x1Fu) == 0x11u, "P130 FDIV 0/0 sets FPRF=QNaN");

    // FSQRT -4.0 -> FX | VX | VXSQRT, FPRF = QNaN (0x11)
    st.fpscr = 0u;
    st.fpr[2] = -4.0;
    const uint32_t fsqrt_3_2 = (63u << 26) | (3u << 21) | (2u << 11) | (22u << 1);
    CHECK(exec1(fsqrt_3_2), "P130 FSQRT(-4) executes");
    CHECK((st.fpscr & (0x80000000u | 0x20000000u | 0x00000200u)) == (0x80000000u | 0x20000000u | 0x00000200u),
          "P130 FSQRT(-4) sets FX|VX|VXSQRT");
    CHECK(((st.fpscr >> 12) & 0x1Fu) == 0x11u, "P130 FSQRT(-4) sets FPRF=QNaN");
}

static void test_phase135_png_ihdr_crc_and_ppu_hot_bb() {
    // 1. IEEE CRC-32 known test vector ("123456789" -> 0xCBF43926)
    const uint8_t tv[9] = {'1','2','3','4','5','6','7','8','9'};
    CHECK(rsx::RsxTextureManager::ComputeCrc32(tv, 9u) == 0xCBF43926u,
          "P135 IEEE CRC-32 vector matches 0xCBF43926");

    // 2. Valid PNG signature + IHDR chunk (128x64, 8-bit RGBA, non-interlaced)
    uint8_t png[33] = {
        0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au,
        0x00u, 0x00u, 0x00u, 0x0Du, // length = 13
        'I', 'H', 'D', 'R',
        0x00u, 0x00u, 0x00u, 0x80u, // width = 128
        0x00u, 0x00u, 0x00u, 0x40u, // height = 64
        8u, 6u, 0u, 0u, 0u,         // 8-bit RGBA, deflate, filter 0, no interlace
        0u, 0u, 0u, 0u              // CRC placeholder
    };
    const uint32_t crc = rsx::RsxTextureManager::ComputeCrc32(png + 12, 17u);
    png[29] = static_cast<uint8_t>((crc >> 24) & 0xFFu);
    png[30] = static_cast<uint8_t>((crc >> 16) & 0xFFu);
    png[31] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
    png[32] = static_cast<uint8_t>(crc & 0xFFu);

    rsx::RsxTextureManager::PngHeaderInfo info;
    CHECK(rsx::RsxTextureManager::ParsePngHeader(png, sizeof(png), info),
          "P135 ParsePngHeader accepts valid PNG IHDR");
    CHECK(info.width == 128u && info.height == 64u && info.bit_depth == 8u && info.color_type == 6u,
          "P135 ParsePngHeader extracts exact IHDR fields");
    CHECK(info.crc32 == crc, "P135 ParsePngHeader reports CRC-32");

    // Corrupt CRC -> must reject
    png[32] ^= 0x01u;
    CHECK(!rsx::RsxTextureManager::ParsePngHeader(png, sizeof(png), info),
          "P135 ParsePngHeader rejects corrupted CRC");

    // 3. PPU hot basic-block profiler triggers on tight loop (>= 64 entries)
    PpuInterpreter ppu(0x10000u);
    ppu.Reset();
    auto& st = ppu.State();
    // 0x1000: addi r3, r3, 1   (14 << 26 | 3<<21 | 3<<16 | 1)
    // 0x1004: b 0x1000         (18 << 26 | (-4 & 0x03FFFFFC))
    ppu.WriteBe32(0x1000u, (14u << 26) | (3u << 21) | (3u << 16) | 1u);
    ppu.WriteBe32(0x1004u, (18u << 26) | (static_cast<uint32_t>(-4) & 0x03FFFFFCu));
    st.cia = 0x1000u;
    st.gpr[3] = 0u;
    ppu.Run(140u); // 70 iterations of the 2-insn loop
    CHECK(st.gpr[3] == 70u, "P135 PPU loop executed 70 iterations");
    CHECK(ppu.BasicBlockHitCount(0x1000u) == 70u, "P135 BB hit count recorded accurately");
    CHECK(st.hot_blocks_detected == 1u, "P135 hot block detected once at threshold 64");
}

static void test_phase140_jpeg_sof_and_spu_hot_bb() {
    // 1. Valid baseline JPEG (SOI + APP0 + SOF0 320x240, 8-bit, 3 components)
    const uint8_t jpg_sof0[] = {
        0xFFu, 0xD8u,                               // SOI
        0xFFu, 0xE0u, 0x00u, 0x04u, 0x00u, 0x00u,   // APP0 (len=4)
        0xFFu, 0xC0u, 0x00u, 0x11u,                 // SOF0 (len=17)
        8u,                                         // precision = 8
        0x00u, 0xF0u,                               // height = 240
        0x01u, 0x40u,                               // width = 320
        3u,                                         // components = 3 (YCbCr)
        1u, 0x22u, 0u, 2u, 0x11u, 1u, 3u, 0x11u, 1u // component descriptors
    };
    rsx::RsxTextureManager::JpegHeaderInfo info;
    CHECK(rsx::RsxTextureManager::ParseJpegHeader(jpg_sof0, sizeof(jpg_sof0), info),
          "P140 ParseJpegHeader accepts valid SOF0");
    CHECK(info.width == 320u && info.height == 240u && info.precision == 8u &&
              info.components == 3u && !info.progressive,
          "P140 SOF0 fields extracted accurately");

    // 2. Valid progressive JPEG (SOF2 640x480, 1 component)
    const uint8_t jpg_sof2[] = {
        0xFFu, 0xD8u,
        0xFFu, 0xC2u, 0x00u, 0x0Bu, // SOF2 (len=11)
        8u,
        0x01u, 0xE0u,               // height = 480
        0x02u, 0x80u,               // width = 640
        1u,                         // grayscale
        1u, 0x11u, 0u
    };
    CHECK(rsx::RsxTextureManager::ParseJpegHeader(jpg_sof2, sizeof(jpg_sof2), info) &&
              info.width == 640u && info.height == 480u && info.components == 1u && info.progressive,
          "P140 ParseJpegHeader handles progressive SOF2");

    // 3. Reject invalid signature and SOS-before-SOF
    const uint8_t bad_sig[] = {0x00u, 0x00u, 0xFFu, 0xC0u, 0x00u, 0x08u};
    const uint8_t sos_early[] = {0xFFu, 0xD8u, 0xFFu, 0xDAu, 0x00u, 0x02u};
    CHECK(!rsx::RsxTextureManager::ParseJpegHeader(bad_sig, sizeof(bad_sig), info),
          "P140 ParseJpegHeader rejects non-JPEG signature");
    CHECK(!rsx::RsxTextureManager::ParseJpegHeader(sos_early, sizeof(sos_early), info),
          "P140 ParseJpegHeader rejects SOS before SOF");

    // 4. SPU hot basic-block profiler triggers on tight loop (>= 64 entries)
    SpuInterpreter spu;
    spu.Reset();
    // 0x00: AI r3, r3, 1   (op8=0x1C << 24 | 1 << 14 | 3 << 7 | 3)
    // 0x04: BR 0x00        (op9=0x64 << 23 | (-1 & 0xFFFF) << 7)
    spu.WriteLsBe32(0x00u, (0x1Cu << 24) | (1u << 14) | (3u << 7) | 3u);
    spu.WriteLsBe32(0x04u, (0x64u << 23) | (0xFFFFu << 7));
    spu.State().pc = 0x00u;
    spu.State().gpr[3].u32[0] = 0u;
    spu.Run(140u); // 70 iterations of the 2-insn loop
    CHECK(spu.State().gpr[3].u32[0] == 70u, "P140 SPU loop executed 70 iterations");
    CHECK(spu.BasicBlockHitCount(0x00u) == 70u, "P140 SPU BB hit count recorded accurately");
    CHECK(spu.State().hot_blocks_detected == 1u, "P140 SPU hot block detected once at threshold 64");
}

static void test_phase145_font_raster_and_ppu_run_bb() {
    // 1. 8x8 ASCII bitmap glyph rasterization ('A' folded from 'a', and out-of-range rejection)
    uint8_t fb[16u * 8u * 4u] = {};
    CHECK(rsx::RsxTextureManager::RasterizeAsciiGlyphRgba8('a', fb, 16u, 255u, 128u, 64u, 255u),
          "P145 RasterizeAsciiGlyphRgba8 accepts lowercase 'a'");
    // Row 0 of 'A' is 0x18 -> pixels x=3 and x=4 lit, x=0 unlit
    CHECK(fb[(0u * 16u + 3u) * 4u + 0u] == 255u &&
              fb[(0u * 16u + 3u) * 4u + 1u] == 128u &&
              fb[(0u * 16u + 3u) * 4u + 2u] == 64u &&
              fb[(0u * 16u + 3u) * 4u + 3u] == 255u,
          "P145 'A' top stroke pixel RGBA exact");
    CHECK(fb[(0u * 16u + 0u) * 4u + 3u] == 0u,
          "P145 'A' background pixel stays transparent");
    CHECK(!rsx::RsxTextureManager::RasterizeAsciiGlyphRgba8('\n', fb, 16u, 255u, 255u, 255u, 255u),
          "P145 rejects control char");
    CHECK(!rsx::RsxTextureManager::RasterizeAsciiGlyphRgba8('A', fb, 4u, 255u, 255u, 255u, 255u),
          "P145 rejects stride < 8");

    // 2. PpuInterpreter::RunBasicBlock stops exactly at branch boundary
    PpuInterpreter ppu(0x10000u);
    ppu.Reset();
    auto& st = ppu.State();
    // 0x1000: addi r3, r0, 10
    // 0x1004: addi r3, r3, 5
    // 0x1008: b 0x1020        (+0x18)
    // 0x1020: addi r3, r3, 7
    ppu.WriteBe32(0x1000u, (14u << 26) | (3u << 21) | (0u << 16) | 10u);
    ppu.WriteBe32(0x1004u, (14u << 26) | (3u << 21) | (3u << 16) | 5u);
    ppu.WriteBe32(0x1008u, (18u << 26) | 0x18u);
    ppu.WriteBe32(0x1020u, (14u << 26) | (3u << 21) | (3u << 16) | 7u);
    st.cia = 0x1000u;

    const uint64_t n1 = ppu.RunBasicBlock(64u);
    CHECK(n1 == 3u && st.gpr[3] == 15u && st.cia == 0x1020u,
          "P145 RunBasicBlock executes 3 insns and stops at branch target 0x1020");
    CHECK(ppu.BasicBlockHitCount(0x1000u) == 1u,
          "P145 RunBasicBlock records basic-block entry hit");

    const uint64_t n2 = ppu.RunBasicBlock(1u);
    CHECK(n2 == 1u && st.gpr[3] == 22u && st.cia == 0x1024u,
          "P145 RunBasicBlock respects max_instructions=1");
}

static void test_phase150_text_blitter_and_spu_run_bb() {
    // 1. Multi-line string blitting with horizontal and vertical clipping
    constexpr uint32_t kW = 24u, kH = 20u; // fits 3 chars wide x 2 lines (y=0, y=9)
    std::vector<uint8_t> fb(kW * kH * 4u, 0u);
    const uint32_t drawn = rsx::RsxTextureManager::RasterizeAsciiStringRgba8(
        "ABXY\nCD\nEF", fb.data(), kW, kH, 0u, 0u, 10u, 200u, 250u, 255u);
    // Line 1: A, B, X drawn (Y clipped horizontally). Line 2: C, D drawn. Line 3: y=18 -> 18+8>20 clipped.
    CHECK(drawn == 5u, "P150 RasterizeAsciiStringRgba8 draws 5 unclipped glyphs");

    // Verify 'A' top stroke on line 1 (x=3, y=0)
    const uint32_t a_off = (0u * kW + 3u) * 4u;
    CHECK(fb[a_off] == 10u && fb[a_off + 1u] == 200u && fb[a_off + 2u] == 250u && fb[a_off + 3u] == 255u,
          "P150 line 1 glyph pixel RGBA exact");
    // Verify 'C' row 0 (0x3C -> x=2 lit) on line 2 (y=9)
    const uint32_t c_off = (9u * kW + 2u) * 4u;
    CHECK(fb[c_off + 3u] == 255u, "P150 newline advances y by 9px");

    // 2. SpuInterpreter::RunBasicBlock stops at branch target and respects max_instructions
    SpuInterpreter spu;
    spu.Reset();
    // 0x00: AI r3, r3, 4   (op8=0x1C << 24 | 4 << 14 | 3 << 7 | 3)
    // 0x04: AI r3, r3, 6   (op8=0x1C << 24 | 6 << 14 | 3 << 7 | 3)
    // 0x08: BR 0x1C        (op9=0x64 << 23 | (+5) << 7)  -> 0x08 + 20 = 0x1C
    // 0x1C: AI r3, r3, 1   (op8=0x1C << 24 | 1 << 14 | 3 << 7 | 3)
    spu.WriteLsBe32(0x00u, (0x1Cu << 24) | (4u << 14) | (3u << 7) | 3u);
    spu.WriteLsBe32(0x04u, (0x1Cu << 24) | (6u << 14) | (3u << 7) | 3u);
    spu.WriteLsBe32(0x08u, (0x64u << 23) | (5u << 7));
    spu.WriteLsBe32(0x1Cu, (0x1Cu << 24) | (1u << 14) | (3u << 7) | 3u);
    spu.State().pc = 0x00u;
    spu.State().gpr[3].u32[0] = 0u;

    const uint64_t n1 = spu.RunBasicBlock(64u);
    CHECK(n1 == 3u && spu.State().gpr[3].u32[0] == 10u && spu.State().pc == 0x1Cu,
          "P150 SPU RunBasicBlock executes 3 insns and stops at branch target 0x1C");
    CHECK(spu.BasicBlockHitCount(0x00u) == 1u, "P150 SPU RunBasicBlock records BB hit");

    const uint64_t n2 = spu.RunBasicBlock(1u);
    CHECK(n2 == 1u && spu.State().gpr[3].u32[0] == 11u && spu.State().pc == 0x20u,
          "P150 SPU RunBasicBlock respects max_instructions=1");
}

static void test_phase155_bmp_decoder_and_media_nids() {
    auto write_le16 = [](uint8_t* p, uint16_t v) {
        p[0] = static_cast<uint8_t>(v & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    };
    auto write_le32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    };

    // 1. 2x2 24-bit bottom-up BMP (row stride = 8 bytes with 2 bytes padding)
    std::vector<uint8_t> bmp24(54u + 16u, 0u);
    bmp24[0] = 'B'; bmp24[1] = 'M';
    write_le32(bmp24.data() + 10, 54u);
    write_le32(bmp24.data() + 14, 40u);
    write_le32(bmp24.data() + 18, 2u);
    write_le32(bmp24.data() + 22, 2u);
    write_le16(bmp24.data() + 26, 1u);
    write_le16(bmp24.data() + 28, 24u);
    // Bottom row (y=1): blue (0,0,255), green (0,255,0)
    bmp24[54] = 255u; bmp24[55] = 0u; bmp24[56] = 0u;
    bmp24[57] = 0u;   bmp24[58] = 255u; bmp24[59] = 0u;
    // Top row (y=0): red (255,0,0), white (255,255,255)
    bmp24[62] = 0u;   bmp24[63] = 0u;   bmp24[64] = 255u;
    bmp24[65] = 255u; bmp24[66] = 255u; bmp24[67] = 255u;

    uint8_t rgba[16] = {};
    rsx::RsxTextureManager::BmpHeaderInfo info;
    CHECK(rsx::RsxTextureManager::DecodeBmpToRgba8(bmp24.data(), bmp24.size(), rgba, sizeof(rgba), info),
          "P155 24-bit bottom-up BMP decoded");
    CHECK(info.width == 2u && info.height == 2u && info.bpp == 24u && !info.top_down,
          "P155 BMP header metadata exact");
    CHECK(rgba[0] == 255u && rgba[1] == 0u && rgba[2] == 0u && rgba[3] == 255u &&
              rgba[8] == 0u && rgba[9] == 0u && rgba[10] == 255u && rgba[11] == 255u,
          "P155 bottom-up BGR->RGBA row flip accurate");

    // 2. 1x2 32-bit top-down BMP (negative height)
    std::vector<uint8_t> bmp32(54u + 8u, 0u);
    bmp32[0] = 'B'; bmp32[1] = 'M';
    write_le32(bmp32.data() + 10, 54u);
    write_le32(bmp32.data() + 14, 40u);
    write_le32(bmp32.data() + 18, 1u);
    write_le32(bmp32.data() + 22, static_cast<uint32_t>(-2));
    write_le16(bmp32.data() + 26, 1u);
    write_le16(bmp32.data() + 28, 32u);
    // y=0 BGRA = (10, 20, 30, 40)
    bmp32[54] = 10u; bmp32[55] = 20u; bmp32[56] = 30u; bmp32[57] = 40u;
    CHECK(rsx::RsxTextureManager::DecodeBmpToRgba8(bmp32.data(), bmp32.size(), rgba, sizeof(rgba), info) &&
              info.top_down && rgba[0] == 30u && rgba[1] == 20u && rgba[2] == 10u && rgba[3] == 40u,
          "P155 32-bit top-down BMP preserves alpha and order");

    // Reject truncated / wrong magic
    CHECK(!rsx::RsxTextureManager::ParseBmpHeader(bmp24.data(), 10u, info),
          "P155 rejects truncated BMP");

    // 3. New media/font HLE NIDs registered in HleModuleRegistry
    HleModuleRegistry hle;
    hle.RegisterCoreModules();
    CHECK(hle.HasFunction("cellPngDec", 0x9CCDCC95u), "P155 cellPngDecReadHeader registered");
    CHECK(hle.HasFunction("cellJpgDec", 0x6D9EBCCFu), "P155 cellJpgDecReadHeader registered");
    CHECK(hle.HasFunction("cellFont", 0xA83D6D90u), "P155 cellFontOpenFontset registered");
    CHECK(hle.HasFunction("cellFont", 0x26D0E860u), "P155 cellFontCloseFont registered");
}

static void test_phase160_tga_decoder_and_150_nids() {
    // 1. 2x2 24-bit bottom-up TGA (image_type=2, desc=0x00)
    std::vector<uint8_t> tga24(18u + 12u, 0u);
    tga24[2] = 2u;   // uncompressed true-color
    tga24[12] = 2u;  // width = 2
    tga24[14] = 2u;  // height = 2
    tga24[16] = 24u; // bpp = 24
    tga24[17] = 0u;  // bottom-up
    // Bottom row (y=1): blue, green
    tga24[18] = 255u; tga24[19] = 0u;   tga24[20] = 0u;
    tga24[21] = 0u;   tga24[22] = 255u; tga24[23] = 0u;
    // Top row (y=0): red, white
    tga24[24] = 0u;   tga24[25] = 0u;   tga24[26] = 255u;
    tga24[27] = 255u; tga24[28] = 255u; tga24[29] = 255u;

    uint8_t rgba[16] = {};
    rsx::RsxTextureManager::TgaHeaderInfo info;
    CHECK(rsx::RsxTextureManager::DecodeTgaToRgba8(tga24.data(), tga24.size(), rgba, sizeof(rgba), info),
          "P160 24-bit bottom-up TGA decoded");
    CHECK(info.width == 2u && info.height == 2u && info.bpp == 24u && !info.top_down,
          "P160 TGA header metadata exact");
    CHECK(rgba[0] == 255u && rgba[1] == 0u && rgba[2] == 0u && rgba[3] == 255u &&
              rgba[8] == 0u && rgba[9] == 0u && rgba[10] == 255u && rgba[11] == 255u,
          "P160 bottom-up TGA BGR->RGBA row flip accurate");

    // 2. 1x1 32-bit top-down TGA with 2-byte ID field
    std::vector<uint8_t> tga32(18u + 2u + 4u, 0u);
    tga32[0] = 2u;    // id_len = 2
    tga32[2] = 2u;
    tga32[12] = 1u;
    tga32[14] = 1u;
    tga32[16] = 32u;
    tga32[17] = 0x20u; // top-down
    tga32[20] = 15u; tga32[21] = 25u; tga32[22] = 35u; tga32[23] = 200u; // BGRA
    CHECK(rsx::RsxTextureManager::DecodeTgaToRgba8(tga32.data(), tga32.size(), rgba, sizeof(rgba), info) &&
              info.top_down && info.data_offset == 20u &&
              rgba[0] == 35u && rgba[1] == 25u && rgba[2] == 15u && rgba[3] == 200u,
          "P160 32-bit top-down TGA with ID field preserves alpha");

    // Reject unsupported RLE TGA (image_type=10)
    tga24[2] = 10u;
    CHECK(!rsx::RsxTextureManager::ParseTgaHeader(tga24.data(), tga24.size(), info),
          "P160 rejects RLE TGA type 10");

    // 3. HLE Registry reaches >= 150 NIDs across media/font/game expansion
    HleModuleRegistry hle;
    hle.RegisterCoreModules();
    CHECK(hle.RegisteredCount() >= 150u, "P160 HLE registry has >= 150 NIDs");
    CHECK(hle.HasFunction("cellPngDec", 0x2310F155u), "P160 cellPngDecDecodeData registered");
    CHECK(hle.HasFunction("cellJpgDec", 0xAF8BB012u), "P160 cellJpgDecDecodeData registered");
    CHECK(hle.HasFunction("cellFont", 0xF0252C0Bu), "P160 cellFontRenderCharGlyphImage registered");
    CHECK(hle.HasFunction("cellGame", 0xDB9819F3u), "P160 cellGameDataCheck registered");
}

static void test_phase165_dds_container_decoder() {
    auto write_le32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    };

    // 1. 4x4 DXT1 DDS container (128B header + 8B block)
    std::vector<uint8_t> dds_dxt1(128u + 8u, 0u);
    dds_dxt1[0] = 'D'; dds_dxt1[1] = 'D'; dds_dxt1[2] = 'S'; dds_dxt1[3] = ' ';
    write_le32(dds_dxt1.data() + 4, 124u);  // dwSize
    write_le32(dds_dxt1.data() + 12, 4u);   // height = 4
    write_le32(dds_dxt1.data() + 16, 4u);   // width = 4
    write_le32(dds_dxt1.data() + 28, 3u);   // mipmaps = 3
    write_le32(dds_dxt1.data() + 80, 0x4u); // DDPF_FOURCC
    write_le32(dds_dxt1.data() + 84, 0x31545844u); // "DXT1"
    // c0 = 0xF800 (red), c1 = 0x001F (blue), all pixels idx 0 (red)
    dds_dxt1[128] = 0x00u; dds_dxt1[129] = 0xF8u;
    dds_dxt1[130] = 0x1Fu; dds_dxt1[131] = 0x00u;

    uint8_t rgba[64] = {};
    rsx::RsxTextureManager::DdsHeaderInfo info;
    CHECK(rsx::RsxTextureManager::DecodeDdsBaseToRgba8(dds_dxt1.data(), dds_dxt1.size(), rgba, sizeof(rgba), info),
          "P165 DXT1 DDS base level decoded");
    CHECK(info.width == 4u && info.height == 4u && info.mipmaps == 3u &&
              info.format == rsx::RsxTextureFormat::COMPRESSED_DXT1,
          "P165 DXT1 DDS header metadata exact");
    CHECK(rgba[0] == 255u && rgba[1] == 0u && rgba[2] == 0u && rgba[3] == 255u,
          "P165 DXT1 DDS decoded pixel 0 is opaque red");

    // 2. 1x1 uncompressed 32-bit ARGB DDS container
    std::vector<uint8_t> dds_argb(128u + 4u, 0u);
    dds_argb[0] = 'D'; dds_argb[1] = 'D'; dds_argb[2] = 'S'; dds_argb[3] = ' ';
    write_le32(dds_argb.data() + 4, 124u);
    write_le32(dds_argb.data() + 12, 1u);
    write_le32(dds_argb.data() + 16, 1u);
    write_le32(dds_argb.data() + 80, 0x40u); // DDPF_RGB
    write_le32(dds_argb.data() + 88, 32u);   // 32 bpp
    dds_argb[128] = 200u; dds_argb[129] = 10u; dds_argb[130] = 20u; dds_argb[131] = 30u; // ARGB
    CHECK(rsx::RsxTextureManager::DecodeDdsBaseToRgba8(dds_argb.data(), dds_argb.size(), rgba, sizeof(rgba), info) &&
              info.format == rsx::RsxTextureFormat::A8R8G8B8 && info.mipmaps == 1u &&
              rgba[0] == 10u && rgba[1] == 20u && rgba[2] == 30u && rgba[3] == 200u,
          "P165 32-bit ARGB DDS converts to RGBA8 accurately");

    // Reject truncated DDS and unknown FourCC
    CHECK(!rsx::RsxTextureManager::ParseDdsHeader(dds_dxt1.data(), 64u, info),
          "P165 rejects truncated DDS");
    write_le32(dds_dxt1.data() + 84, 0x39393939u);
    CHECK(!rsx::RsxTextureManager::ParseDdsHeader(dds_dxt1.data(), dds_dxt1.size(), info),
          "P165 rejects unknown DDS FourCC");
}

static void test_phase170_phase_c_close() {
    using IC = rsx::RsxTextureManager::ImageContainer;

    // 1. DetectImageContainer across all 5 supported headers + unknown
    const uint8_t png_sig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    const uint8_t jpg_sig[4] = {0xFFu, 0xD8u, 0xFFu, 0xE0u};
    const uint8_t bmp_sig[4] = {'B', 'M', 0u, 0u};
    const uint8_t dds_sig[4] = {'D', 'D', 'S', ' '};
    const uint8_t unk_sig[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};

    CHECK(rsx::RsxTextureManager::DetectImageContainer(png_sig, sizeof(png_sig)) == IC::Png, "P170 detects PNG");
    CHECK(rsx::RsxTextureManager::DetectImageContainer(jpg_sig, sizeof(jpg_sig)) == IC::Jpeg, "P170 detects JPEG");
    CHECK(rsx::RsxTextureManager::DetectImageContainer(bmp_sig, sizeof(bmp_sig)) == IC::Bmp, "P170 detects BMP");
    CHECK(rsx::RsxTextureManager::DetectImageContainer(dds_sig, sizeof(dds_sig)) == IC::Dds, "P170 detects DDS");
    CHECK(rsx::RsxTextureManager::DetectImageContainer(unk_sig, sizeof(unk_sig)) == IC::Unknown, "P170 returns Unknown");

    // 2. DecodeContainerToRgba8 auto-dispatches 1x1 32-bit TGA
    std::vector<uint8_t> tga(18u + 4u, 0u);
    tga[2] = 2u; tga[12] = 1u; tga[14] = 1u; tga[16] = 32u; tga[17] = 0x20u;
    tga[18] = 5u; tga[19] = 15u; tga[20] = 25u; tga[21] = 255u; // BGRA
    uint8_t rgba[4] = {};
    uint32_t w = 0, h = 0;
    IC detected = IC::Unknown;
    CHECK(rsx::RsxTextureManager::DecodeContainerToRgba8(tga.data(), tga.size(), rgba, sizeof(rgba), w, h, detected),
          "P170 DecodeContainerToRgba8 decodes TGA");
    CHECK(detected == IC::Tga && w == 1u && h == 1u &&
              rgba[0] == 25u && rgba[1] == 15u && rgba[2] == 5u && rgba[3] == 255u,
          "P170 auto-decoded TGA metadata and RGBA exact");

    // 3. Reject encrypted SCE\0 magic (no DRM bypass) including truncated <64B buffer
    const uint8_t sce_short[16] = {'S', 'C', 'E', 0u, 0u, 0u, 0u, 2u};
    PpuInterpreter ppu(0x10000u);
    ElfLoadResult res = Elf64Loader::LoadIntoPpu(ppu, sce_short, sizeof(sce_short));
    CHECK(Elf64Loader::IsSelfMagic(sce_short, sizeof(sce_short)) && !res.success && res.is_encrypted_self,
          "P170 short SCE\\0 buffer detected and rejected (no DRM bypass)");
}

static void test_phase175_conformance_audit() {
    // 1. PPU reset & context-switch invariants
    {
        PpuInterpreter ppu(0x10000u);
        ppu.Reset();
        auto& st = ppu.State();
        ppu.WriteBe32(0x1000u, (14u << 26) | (3u << 21) | (0u << 16) | 1u);
        st.cia = 0x1000u;
        st.reservation_valid = true;
        st.reservation_addr = 0x2000u;
        ppu.RunBasicBlock(1u);
        CHECK(ppu.BasicBlockHitCount(0x1000u) == 1u, "P175 PPU BB profiler recorded entry");
        PpuState saved, next{};
        next.cia = 0x1000u;
        ppu.SwitchContext(saved, next);
        CHECK(!ppu.State().reservation_valid, "P175 PPU SwitchContext clears LL/SC reservation");
        ppu.Reset();
        CHECK(ppu.BasicBlockHitCount(0x1000u) == 0u && ppu.State().hot_blocks_detected == 0u,
              "P175 PPU Reset clears BB profiler and hot block count");
    }

    // 2. SPU reset invariant
    {
        SpuInterpreter spu;
        spu.Reset();
        spu.WriteLsBe32(0x00u, (0x1Cu << 24) | (1u << 14) | (3u << 7) | 3u);
        spu.State().pc = 0x00u;
        spu.RunBasicBlock(1u);
        CHECK(spu.BasicBlockHitCount(0x00u) == 1u, "P175 SPU BB profiler recorded entry");
        spu.Reset();
        CHECK(spu.BasicBlockHitCount(0x00u) == 0u && spu.State().hot_blocks_detected == 0u &&
                  !spu.State().decrementer_running,
              "P175 SPU Reset clears BB profiler and decrementer_running");
    }

    // 3. HLE unique NID floor (>= 150) & RSX texture manager clear invariant
    {
        HleModuleRegistry hle;
        hle.RegisterCoreModules();
        CHECK(hle.RegisteredCount() >= 150u, "P175 HLE unique NID floor >= 150 maintained");

        rsx::RsxTextureManager tex;
        tex.RegisterTexture(0x1000u, 16u, 16u, 1u, rsx::RsxTextureFormat::A8R8G8B8, 1u);
        tex.EnsureUploaded(0x1000u, 1u, false);
        CHECK(tex.UploadedBytes() > 0u, "P175 RSX texture uploaded bytes tracked");
        tex.Clear();
        CHECK(tex.UploadedBytes() == 0u && tex.EntryCount() == 0u,
              "P175 RSX texture Clear zeroes bytes and entries");
    }

    // 4. MemoryBudget hard cap <= 2.3 GB
    {
        CHECK(kMemoryLimitBytes <= 2'300'000'000ULL && kMemoryEvictThreshold < kMemoryLimitBytes,
              "P175 MemoryBudget hard cap <= 2.3 GB and evict threshold below limit");
    }
}

static void test_phase180_audio_volume_and_lru_eviction() {
    // 1. AudioBridge master_volume_ scaling & clamping
    {
        AudioBridge audio(64u);
        audio.SetOutputSampleRate(48000u);
        const float in_samples[4] = {0.8f, -0.6f, 0.4f, -0.2f};
        float out_samples[4] = {};

        audio.SetMasterVolume(0.5f);
        CHECK(audio.MasterVolume() == 0.5f, "P180 MasterVolume set to 0.5");
        CHECK(audio.PushFrames(in_samples, 2u) == 2u, "P180 PushFrames accepted 2 frames");
        CHECK(audio.PullFrames(out_samples, 2u) == 2u, "P180 PullFrames produced 2 frames");
        CHECK(std::fabs(out_samples[0] - 0.4f) < 1e-5f && std::fabs(out_samples[1] - (-0.3f)) < 1e-5f,
              "P180 PullFrames scales stereo samples by master_volume_=0.5");

        audio.SetMasterVolume(0.0f);
        audio.PushFrames(in_samples, 1u);
        audio.PullFrames(out_samples, 1u);
        CHECK(out_samples[0] == 0.0f && out_samples[1] == 0.0f,
              "P180 master_volume_=0 mutes output");

        audio.SetMasterVolume(2.5f);
        CHECK(audio.MasterVolume() == 1.0f, "P180 MasterVolume clamps >1.0 to 1.0");
        audio.SetMasterVolume(-1.0f);
        CHECK(audio.MasterVolume() == 0.0f, "P180 MasterVolume clamps <0.0 to 0.0");
    }

    // 2. RsxTextureManager LRU eviction order & re-upload
    {
        rsx::RsxTextureManager tex;
        tex.RegisterTexture(0x1000u, 8u, 8u, 1u, rsx::RsxTextureFormat::A8R8G8B8, 1u); // oldest
        tex.RegisterTexture(0x2000u, 8u, 8u, 1u, rsx::RsxTextureFormat::A8R8G8B8, 5u);
        tex.RegisterTexture(0x3000u, 8u, 8u, 1u, rsx::RsxTextureFormat::A8R8G8B8, 9u); // newest
        CHECK(tex.EnsureUploaded(0x1000u, 1u, true) &&
                  tex.EnsureUploaded(0x2000u, 5u, true) &&
                  tex.EnsureUploaded(0x3000u, 9u, true),
              "P180 three textures uploaded");
        const uint64_t one_tex_bytes = tex.Find(0x1000u)->estimated_bytes;
        const uint64_t freed = tex.EvictLRU(one_tex_bytes);
        CHECK(freed >= one_tex_bytes, "P180 EvictLRU freed at least one texture");
        CHECK(!tex.Find(0x1000u)->uploaded && tex.Find(0x2000u)->uploaded && tex.Find(0x3000u)->uploaded,
              "P180 EvictLRU evicted oldest entry (0x1000) first");
        CHECK(tex.EnsureUploaded(0x1000u, 10u, true) && tex.Find(0x1000u)->uploaded,
              "P180 evicted texture re-uploads cleanly");
        tex.Clear();
    }
}

static void test_phase190_input_and_pipeline_cache_conformance() {
    // 1. InputBridge multi-pad isolation, pressed/released edges, rumble, DisconnectAll
    {
        InputBridge input;
        CHECK(input.ConnectedCount() == 0u, "P190 initial connected pad count is 0");

        PadState p0{};
        p0.connected = true;
        p0.rumble_supported = true;
        p0.buttons = 0x0001u | 0x0004u;
        p0.lx = 200u;
        input.UpdatePad(0u, p0);

        PadState p1{};
        p1.connected = true;
        p1.buttons = 0x0008u;
        input.UpdatePad(1u, p1);

        CHECK(input.ConnectedCount() == 2u, "P190 two pads connected");
        CHECK(input.GetPressedEdges(0u) == (0x0001u | 0x0004u), "P190 pad0 initial pressed edges exact");
        CHECK(input.GetReleasedEdges(0u) == 0u, "P190 pad0 initial released edges zero");
        CHECK(input.GetPressedEdges(1u) == 0x0008u && input.GetPad(1u).lx == 128u,
              "P190 pad1 isolated from pad0");

        // Second update: release 0x0001, press 0x0010, keep 0x0004
        p0.buttons = 0x0004u | 0x0010u;
        input.UpdatePad(0u, p0);
        CHECK(input.GetPressedEdges(0u) == 0x0010u, "P190 pad0 rising edge 0x0010");
        CHECK(input.GetReleasedEdges(0u) == 0x0001u, "P190 pad0 falling edge 0x0001");

        // Rumble isolation and bounds
        input.SetRumble(0u, 120u, 240u);
        input.SetRumble(InputBridge::kMaxPads + 3u, 99u, 99u); // out-of-range ignored
        CHECK(input.GetRumbleSmall(0u) == 120u && input.GetRumbleLarge(0u) == 240u,
              "P190 pad0 rumble motors stored");
        CHECK(input.GetRumbleSmall(1u) == 0u && input.GetRumbleLarge(1u) == 0u,
              "P190 pad1 rumble unaffected");

        input.DisconnectAll();
        CHECK(input.ConnectedCount() == 0u && input.GetRumbleSmall(0u) == 0u &&
                  input.GetRumbleLarge(0u) == 0u && input.GetPad(0u).buttons == 0u,
              "P190 DisconnectAll resets pads and rumble");
    }

    // 2. RsxPipelineCache hit/miss, hash sensitivity, LRU eviction, and in-place replacement (no eviction)
    {
        rsx::PipelineKey k1{};
        k1.vp_hash = 0x1111u;
        k1.fp_hash = 0x2222u;
        k1.depth_test = true;
        rsx::PipelineKey k2 = k1;
        k2.depth_test = false;
        CHECK(k1.ComputeHash() != k2.ComputeHash(),
              "P190 PipelineKey::ComputeHash distinguishes depth_test");

        rsx::RsxPipelineCache cache;
        rsx::PipelineCacheEntry e{};
        e.key_hash = k1.ComputeHash();
        e.vertex_wgsl = "vs_main";
        e.fragment_wgsl = "fs_main";
        e.last_used_frame = 1u;
        CHECK(cache.Lookup(e.key_hash, 1u) == nullptr && cache.Misses() == 1u,
              "P190 initial cache lookup is a miss");
        CHECK(cache.Insert(e) && cache.Size() == 1u, "P190 inserted entry 1");
        CHECK(cache.Lookup(e.key_hash, 2u) != nullptr && cache.Hits() == 1u,
              "P190 second lookup is a hit");

        // Fill cache to kMaxEntries
        for (size_t i = 1; i < rsx::RsxPipelineCache::kMaxEntries; ++i) {
            rsx::PipelineCacheEntry fill{};
            fill.key_hash = 0x100000ULL + i;
            fill.vertex_wgsl = "v";
            fill.fragment_wgsl = "f";
            fill.last_used_frame = 10u + i;
            cache.Insert(fill);
        }
        CHECK(cache.Size() == rsx::RsxPipelineCache::kMaxEntries,
              "P190 cache filled to kMaxEntries (512)");

        // In-place replacement of an existing key MUST NOT trigger LRU eviction
        const uint64_t existing_key = 0x100000ULL + 5u;
        rsx::PipelineCacheEntry updated{};
        updated.key_hash = existing_key;
        updated.vertex_wgsl = "v_updated";
        updated.fragment_wgsl = "f_updated";
        updated.last_used_frame = 999u;
        CHECK(cache.Insert(updated), "P190 in-place update succeeded");
        CHECK(cache.Size() == rsx::RsxPipelineCache::kMaxEntries,
              "P190 in-place update at kMaxEntries did not evict another entry");
        const auto* looked = cache.Lookup(existing_key, 1000u);
        CHECK(looked != nullptr && looked->vertex_wgsl == "v_updated",
              "P190 in-place updated payload preserved");

        // Inserting a brand-new key at capacity triggers LRU eviction of oldest frame (k1, frame=2)
        rsx::PipelineCacheEntry brand_new{};
        brand_new.key_hash = 0x999999ULL;
        brand_new.vertex_wgsl = "v_new";
        brand_new.fragment_wgsl = "f_new";
        brand_new.last_used_frame = 1001u;
        CHECK(cache.Insert(brand_new) && cache.Lookup(0x999999ULL, 1001u) != nullptr,
              "P190 new key inserted at capacity");
        CHECK(cache.Lookup(e.key_hash, 1002u) == nullptr,
              "P190 oldest entry evicted on new key insert");

        cache.Clear();
        CHECK(cache.Size() == 0u && cache.CacheBytes() == 0u,
              "P190 Clear resets size and byte accounting");
    }
}

static void test_phase200_final_architecture_audit() {
    // Integrated Phase D close audit across PPU, SPU, HLE, RSX, and DRM-rejection invariants
    // 1. PPU: MTFSB1/MTFSB0 + RunBasicBlock
    {
        PpuInterpreter ppu(0x10000u);
        ppu.Reset();
        // mtfsb1 2 (sets FPSCR FX bit 29 = 0x80000000? crbD=0 is MSB) -> set bit 31 (RN lsb) via mtfsb1 31
        ppu.WriteBe32(0x1000u, (63u << 26) | (31u << 21) | (38u << 1)); // mtfsb1 31
        ppu.WriteBe32(0x1004u, (63u << 26) | (31u << 21) | (70u << 1)); // mtfsb0 31
        ppu.State().cia = 0x1000u;
        ppu.RunBasicBlock(1u);
        CHECK((ppu.State().fpscr & 0x1u) == 1u, "P200 PPU MTFSB1 sets FPSCR RN bit 31");
        ppu.RunBasicBlock(1u);
        CHECK((ppu.State().fpscr & 0x1u) == 0u, "P200 PPU MTFSB0 clears FPSCR RN bit 31");
    }

    // 2. SPU: RunBasicBlock + decrementer timer event + signal OR mode
    {
        SpuInterpreter spu;
        spu.Reset();
        spu.SetSignal1Mode(true); // OR mode
        spu.WriteSignal1(0x01u);
        spu.WriteSignal1(0x04u);
        CHECK(spu.State().sig_notify1 == 0x05u, "P200 SPU signal1 OR mode accumulates bits");

        // Write decrementer = 1 (WRCH SPU_WrDec = ch 7), then step 2 LNOPs
        spu.State().gpr[3].u32[0] = 1u;
        spu.WriteLsBe32(0x00u, (0x10Du << 21) | (7u << 7) | 3u); // wrch $ch7, $3
        spu.WriteLsBe32(0x04u, (0x001u << 21));                 // lnop
        spu.WriteLsBe32(0x08u, (0x001u << 21));                 // lnop
        spu.State().pc = 0x00u;
        spu.Step(); // wrch loads dec=1, does not tick on write cycle
        spu.Step(); // dec ticks 1 -> 0
        spu.Step(); // dec wraps 0 -> 0xFFFFFFFF, raises SPU_EVENT_TM (bit 5)
        CHECK((spu.State().event_status & (1u << 5)) != 0u,
              "P200 SPU decrementer underflow raises SPU_EVENT_TM (bit 5)");
    }

    // 3. HLE unique NID floor (>= 150) & RSX unified container + text blitter
    {
        HleModuleRegistry hle;
        hle.RegisterCoreModules();
        CHECK(hle.RegisteredCount() >= 150u, "P200 HLE unique NID count >= 150");

        uint8_t fb[32u * 16u * 4u] = {};
        const uint32_t drawn = rsx::RsxTextureManager::RasterizeAsciiStringRgba8(
            "RPCS3\nWASM", fb, 32u, 16u, 0u, 0u, 0x00u, 0xFFu, 0x00u, 0xFFu);
        CHECK(drawn > 0u, "P200 RSX ASCII string blitter renders pixels");

        const uint8_t png_sig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
        CHECK(rsx::RsxTextureManager::DetectImageContainer(png_sig, sizeof(png_sig)) ==
                  rsx::RsxTextureManager::ImageContainer::Png,
              "P200 RSX unified container detector identifies PNG");
    }

    // 4. Policy invariant: encrypted SCE\0 SELF/SPRX must ALWAYS be rejected
    {
        const uint8_t sce[8] = {'S', 'C', 'E', 0u, 0u, 0u, 0u, 2u};
        PpuInterpreter ppu(0x10000u);
        ElfLoadResult res = Elf64Loader::LoadIntoPpu(ppu, sce, sizeof(sce));
        CHECK(Elf64Loader::IsSelfMagic(sce, sizeof(sce)) && !res.success && res.is_encrypted_self,
              "P200 encrypted SCE\\0 rejected without DRM bypass");
    }
}

static void test_phase205_iso9660_loader() {
    auto write_le32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    };
    auto write_be16 = [](uint8_t* p, uint16_t v) {
        p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[1] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto write_be32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[3] = static_cast<uint8_t>(v & 0xFFu);
    };
    auto write_be64 = [&](uint8_t* p, uint64_t v) {
        write_be32(p, static_cast<uint32_t>(v >> 32));
        write_be32(p + 4, static_cast<uint32_t>(v & 0xFFFFFFFFu));
    };
    auto append_dir_rec = [&](std::vector<uint8_t>& iso, size_t& pos,
                              uint32_t lba, uint32_t sz, uint8_t flags,
                              const std::string& id) {
        uint8_t rec_len = static_cast<uint8_t>(33 + id.size());
        if (rec_len & 1u) ++rec_len;
        iso[pos] = rec_len;
        write_le32(&iso[pos + 2], lba);
        write_be32(&iso[pos + 6], lba);
        write_le32(&iso[pos + 10], sz);
        write_be32(&iso[pos + 14], sz);
        iso[pos + 25] = flags;
        iso[pos + 32] = static_cast<uint8_t>(id.size());
        std::memcpy(&iso[pos + 33], id.data(), id.size());
        pos += rec_len;
    };

    auto make_minimal_iso = [&](const std::vector<uint8_t>& eboot_bytes, bool include_boot) {
        constexpr uint32_t kSec = Iso9660Reader::kSectorSize;
        // Sectors: 16=PVD, 17=VDST, 18=root dir, 19=PS3_GAME, 20=USRDIR, 21+=EBOOT.BIN
        const uint32_t eboot_secs = static_cast<uint32_t>((eboot_bytes.size() + kSec - 1u) / kSec);
        const uint32_t total_secs = 21u + (include_boot ? std::max(1u, eboot_secs) : 1u);
        std::vector<uint8_t> iso(static_cast<size_t>(total_secs) * kSec, 0u);

        // Sector 16: PVD
        uint8_t* pvd = &iso[16u * kSec];
        pvd[0] = 0x01u;
        std::memcpy(pvd + 1, "CD001", 5);
        pvd[6] = 0x01u;
        const std::string vol = "HOMEBREW_ISO";
        std::memset(pvd + 40, ' ', 32);
        std::memcpy(pvd + 40, vol.data(), vol.size());
        pvd[156] = 34u;
        write_le32(pvd + 158, 18u);
        write_be32(pvd + 162, 18u);
        write_le32(pvd + 166, kSec);
        write_be32(pvd + 170, kSec);

        // Sector 17: Terminator
        uint8_t* term = &iso[17u * kSec];
        term[0] = 0xFFu;
        std::memcpy(term + 1, "CD001", 5);
        term[6] = 0x01u;

        // Sector 18: root dir -> PS3_GAME
        size_t pos = 18u * kSec;
        append_dir_rec(iso, pos, 18u, kSec, 0x02u, std::string(1, '\0'));
        append_dir_rec(iso, pos, 18u, kSec, 0x02u, std::string(1, '\1'));
        append_dir_rec(iso, pos, 19u, kSec, 0x02u, "PS3_GAME");

        // Sector 19: PS3_GAME -> USRDIR
        pos = 19u * kSec;
        append_dir_rec(iso, pos, 19u, kSec, 0x02u, std::string(1, '\0'));
        append_dir_rec(iso, pos, 18u, kSec, 0x02u, std::string(1, '\1'));
        append_dir_rec(iso, pos, 20u, kSec, 0x02u, "USRDIR");

        // Sector 20: USRDIR -> EBOOT.BIN;1
        pos = 20u * kSec;
        append_dir_rec(iso, pos, 20u, kSec, 0x02u, std::string(1, '\0'));
        append_dir_rec(iso, pos, 19u, kSec, 0x02u, std::string(1, '\1'));
        if (include_boot) {
            append_dir_rec(iso, pos, 21u, static_cast<uint32_t>(eboot_bytes.size()), 0x00u, "EBOOT.BIN;1");
            std::memcpy(&iso[21u * kSec], eboot_bytes.data(), eboot_bytes.size());
        }
        return iso;
    };

    // Build minimal valid PPC64 BE ELF64 with 1 PT_LOAD segment containing `li r3, 0x42`
    std::vector<uint8_t> elf(256u, 0u);
    elf[0] = 0x7Fu; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2u; // ELFCLASS64
    elf[5] = 2u; // ELFDATA2MSB
    elf[6] = 1u; // EV_CURRENT
    write_be16(&elf[16], 2u);     // ET_EXEC
    write_be16(&elf[18], 21u);    // EM_PPC64
    write_be32(&elf[20], 1u);     // e_version
    write_be64(&elf[24], 0x10000ULL); // e_entry
    write_be64(&elf[32], 64ULL);      // e_phoff
    write_be16(&elf[52], 64u);        // e_ehsize
    write_be16(&elf[54], 56u);        // e_phentsize
    write_be16(&elf[56], 1u);         // e_phnum

    // Program header 0: PT_LOAD at offset 128, vaddr 0x10000, size 4
    write_be32(&elf[64], 1u);          // PT_LOAD
    write_be32(&elf[68], 5u);          // PF_R | PF_X
    write_be64(&elf[72], 128ULL);      // p_offset
    write_be64(&elf[80], 0x10000ULL);  // p_vaddr
    write_be64(&elf[88], 0x10000ULL);  // p_paddr
    write_be64(&elf[96], 4ULL);        // p_filesz
    write_be64(&elf[104], 4ULL);       // p_memsz
    write_be32(&elf[128], (14u << 26) | (3u << 21) | 0x42u); // li r3, 0x42

    // 1. Valid unencrypted homebrew ISO9660
    {
        const auto iso = make_minimal_iso(elf, true);
        CHECK(Iso9660Reader::IsIso9660(iso.data(), iso.size()), "P205 IsIso9660 detects valid PVD");

        Iso9660Reader reader;
        std::string err;
        CHECK(reader.Parse(iso.data(), iso.size(), &err), "P205 Parse succeeds on valid ISO");
        CHECK(reader.VolumeId() == "HOMEBREW_ISO", "P205 VolumeId parsed and trimmed");

        IsoFileEntry eboot;
        CHECK(reader.FindFile("ps3_game/usrdir/eboot.bin", eboot),
              "P205 case-insensitive FindFile strips ';1' suffix");
        CHECK(eboot.size == elf.size(), "P205 EBOOT.BIN size matches");

        PpuInterpreter ppu(0x20000u);
        const IsoLoadResult res = Iso9660Reader::LoadBootElfIntoPpu(ppu, iso.data(), iso.size());
        CHECK(res.success && !res.is_encrypted_self, "P205 unencrypted ISO EBOOT.BIN loads cleanly");
        CHECK(res.boot_path == "PS3_GAME/USRDIR/EBOOT.BIN", "P205 boot_path exact");
        CHECK(ppu.Step() && ppu.State().gpr[3] == 0x42ULL, "P205 booted instruction executes li r3, 0x42");
    }

    // 2. ISO containing encrypted SCE\0 EBOOT.BIN must ALWAYS be rejected (no DRM bypass)
    {
        const std::vector<uint8_t> fake_self = {'S', 'C', 'E', 0u, 0u, 0u, 0u, 2u, 0u, 0u, 0u, 0u};
        const auto iso = make_minimal_iso(fake_self, true);
        PpuInterpreter ppu(0x20000u);
        const IsoLoadResult res = Iso9660Reader::LoadBootElfIntoPpu(ppu, iso.data(), iso.size());
        CHECK(!res.success && res.is_encrypted_self,
              "P205 ISO containing encrypted SCE\\0 EBOOT.BIN rejected (no DRM bypass)");
    }

    // 3. Invalid / truncated / missing boot executable
    {
        const uint8_t garbage[64] = {'N', 'O', 'T', 'I', 'S', 'O'};
        CHECK(!Iso9660Reader::IsIso9660(garbage, sizeof(garbage)), "P205 rejects truncated buffer");

        const auto empty_iso = make_minimal_iso({}, false);
        PpuInterpreter ppu(0x20000u);
        const IsoLoadResult res = Iso9660Reader::LoadBootElfIntoPpu(ppu, empty_iso.data(), empty_iso.size());
        CHECK(!res.success && res.boot_file_not_found && !res.is_encrypted_self,
              "P205 ISO without EBOOT.BIN or *.elf reports boot_file_not_found");
    }
}

static void test_phase210_four_pillars() {
    // 1. Direct-threaded PPU IR Micro-JIT (correctness, SMC invalidation, and 1M-insn benchmark)
    {
        PpuInterpreter ppu(0x20000u);
        ppu.Reset();
        // Loop at 0x1000:
        //   0x1000: addi r3, r3, 1
        //   0x1004: addi r4, r4, 2
        //   0x1008: add  r5, r3, r4
        //   0x100C: bdnz 0x1000 (bo=16, bi=0, bd=-12)
        //   0x1010: stw  r5, 0x2000(r0)
        //   0x1014: blr
        ppu.WriteBe32(0x1000u, (14u << 26) | (3u << 21) | (3u << 16) | 1u);
        ppu.WriteBe32(0x1004u, (14u << 26) | (4u << 21) | (4u << 16) | 2u);
        ppu.WriteBe32(0x1008u, (31u << 26) | (5u << 21) | (3u << 16) | (4u << 11) | (266u << 1));
        ppu.WriteBe32(0x100Cu, (16u << 26) | (16u << 21) | (0u << 16) | (static_cast<uint32_t>(-12) & 0xFFFCu));
        ppu.WriteBe32(0x1010u, (36u << 26) | (5u << 21) | (0u << 16) | 0x2000u);
        ppu.WriteBe32(0x1014u, (19u << 26) | (20u << 21) | (16u << 1));

        ppu.State().cia = 0x1000u;
        ppu.State().ctr = 250000ULL;
        ppu.State().lr = 0x1020u;

        PpuJitIr jit;
        const auto t0 = std::chrono::steady_clock::now();
        const uint64_t ran = jit.Execute(ppu, 1000002ULL);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double mips = (ms > 0.0) ? (static_cast<double>(ran) / (ms * 1000.0)) : 0.0;
        std::printf("[BENCH] PPU Threaded IR JIT: %llu insns in %.2f ms (%.2f MIPS, blocks=%llu)\n",
                    static_cast<unsigned long long>(ran), ms, mips,
                    static_cast<unsigned long long>(jit.Stats().compiled_blocks));

        uint32_t stored = 0;
        ppu.ReadBe32(0x2000u, stored);
        CHECK(ppu.State().gpr[3] == 250000ULL && ppu.State().gpr[4] == 500000ULL &&
                  ppu.State().gpr[5] == 750000ULL && stored == 750000u,
              "P210 PpuJitIr computes exact loop result and stores to guest BE memory");
        CHECK(ppu.State().cia == 0x1020u, "P210 PpuJitIr BLR returns to LR");
        CHECK(jit.InvalidateRange(0x1000u, 16u) >= 1u, "P210 PpuJitIr invalidates SMC range");
    }

    // 2. Real NV4097 VP (dual-issue MAD+RCP) & FP (TEX+LRP+saturate) microcode decoding
    {
        rsx::RsxShaderTranslator tr;
        // VP: vec_op=0x04 (MAD), sca_op=0x02 (RCP), dst=0 output, end=1
        const uint32_t vp_d0 = (1u << 29); // src0 neg
        const uint32_t vp_d1 = (0x02u << 27) | (0x04u << 22) | (1u << 12) | (0u << 8) | 2u;
        const uint32_t vp_d2 = (0xE4u << 24) | (3u << 16) | (0xE4u << 8) | 0xE4u;
        const uint32_t vp_d3 = (3u << 30) | (0xFu << 13) | (0x1u << 9) | 0x80u | 1u;
        const auto vp_res = tr.TranslateRawVertexProgram({vp_d0, vp_d1, vp_d2, vp_d3});
        CHECK(vp_res.success && vp_res.instruction_count == 2u,
              "P210 dual-issue VP MAD+RCP decodes into 2 IR ops");
        CHECK(vp_res.wgsl.find("vec4<f32>(1.0) /") != std::string::npos,
              "P210 VP WGSL emits scalar reciprocal");

        // FP: op=0x17 (TEX) then op=0x2A (LRP, sat=1, end=1)
        const uint32_t fp0_d0 = (0x17u << 24) | (1u << 17) | (0xFu << 9) | (1u << 1);
        const uint32_t fp1_d0 = (0x2Au << 24) | (1u << 13) | (0xFu << 9) | 1u;
        const auto fp_res = tr.TranslateRawFragmentProgram({
            fp0_d0, 0x0001u, 0u, 0u,
            fp1_d0, 0x0002u, 0x0007u, 0x0003u
        });
        CHECK(fp_res.success && fp_res.instruction_count == 2u,
              "P210 FP TEX+LRP decodes into 2 IR ops");
        CHECK(fp_res.wgsl.find("mix(") != std::string::npos && fp_res.wgsl.find("clamp(") != std::string::npos,
              "P210 FP WGSL emits mix() for LRP and clamp() for saturate");
    }

    // 3. Priority-based preemptive LV2 PPU thread scheduler
    {
        Lv2PriorityScheduler sched;
        PpuState s1{}, s2{}, s3{};
        s1.cia = 0x1000u; s1.reservation_valid = true;
        s2.cia = 0x2000u;
        s3.cia = 0x3000u;
        sched.AddThread(1u, 1000, s1); // low prio
        sched.AddThread(2u, 1000, s2); // equal prio (round-robin)
        sched.AddThread(3u, 500, s3);  // high prio

        CHECK(sched.Tick(0u, 0u) == 3u, "P210 scheduler picks highest-priority thread (tid=3, prio=500)");
        sched.SleepThreadUntil(3u, 5000u);
        CHECK(sched.Tick(100u, 0u) == 1u, "P210 sleeping high-prio thread yields to tid=1");
        CHECK(sched.Tick(200u, 1000u, 1000u) == 2u, "P210 equal-prio quantum expiry round-robins tid=1 -> tid=2");
        CHECK(sched.Tick(5000u, 100u, 1000u) == 3u, "P210 woken high-prio thread preempts tid=2");
        CHECK(sched.PreemptionCount() >= 2u, "P210 preemption count tracked");

        PpuState active = s1;
        CHECK(sched.SwitchContext(1u, 2u, active) && !active.reservation_valid && active.cia == 0x2000u,
              "P210 scheduler SwitchContext restores state and clears LL/SC reservation");
    }

    // 4. Stateful cellGcmSys FIFO/label/flip queue & cellSpurs priority workload scheduler
    {
        HleGcmFifoState gcm;
        CHECK(gcm.InitFifo(0x10000000u, 0x10000u), "P210 GCM InitFifo succeeds");
        CHECK(gcm.SetPut(0x10000100u) && gcm.Put() == 0x10000100u, "P210 GCM SetPut updates ring");
        CHECK(!gcm.SetPut(0x20000000u), "P210 GCM SetPut rejects out-of-range pointer");
        gcm.WriteLabel(7u, 0xDEADBEEFu);
        CHECK(gcm.ReadLabel(7u) == 0xDEADBEEFu, "P210 GCM label read/write exact");
        CHECK(gcm.QueueFlip(0u, 1u) && gcm.QueueFlip(1u, 1u) && gcm.FlipStatus() == 1u,
              "P210 GCM flip queue enqueues pending flips");
        HleGcmFifoState::FlipEntry fe;
        CHECK(gcm.CompleteNextFlip(fe) && fe.buffer_id == 0u && gcm.PendingFlipCount() == 1u,
              "P210 GCM CompleteNextFlip pops FIFO order");

        HleSpursScheduler spurs;
        const uint32_t low_id = spurs.AddWorkload("physics_bg", 10u);
        const uint32_t hi_id = spurs.AddWorkload("audio_mix", 2u);
        spurs.SignalReady(low_id, 1u);
        spurs.SignalReady(hi_id, 1u);
        CHECK(spurs.DispatchNext() == hi_id, "P210 SPURS dispatches higher-priority workload first");
        CHECK(spurs.DispatchNext() == low_id, "P210 SPURS dispatches lower-priority workload next");
        CHECK(spurs.DispatchNext() == 0u, "P210 SPURS returns 0 when idle");
    }
}

static void test_phase215_full_path_integration() {
    // 1. Lv2Bridge -> Lv2PriorityScheduler wiring
    {
        Lv2Bridge lv2;
        PpuState st{};
        std::vector<uint8_t> mem(0x20000u, 0u);
        st.gpr[3] = 0x1000u; // out_id_addr
        st.gpr[4] = 0x4000u; // entry
        st.gpr[5] = 0x77u;   // arg
        st.gpr[6] = 600u;    // priority
        st.gpr[7] = 0x10000u;
        st.gpr[8] = 1u;      // joinable
        CHECK(lv2.HandleSyscall(st, mem.data(), static_cast<uint32_t>(mem.size()), 52u) == 0,
              "P215 SYS_PPU_THREAD_CREATE succeeds");
        Lv2SchedEntry e;
        CHECK(lv2.Scheduler().GetEntry(2u, e) && e.priority == 600 && e.ctx.cia == 0x4000u,
              "P215 created thread registered in Lv2PriorityScheduler");

        CHECK(lv2.HandleSyscall(st, mem.data(), static_cast<uint32_t>(mem.size()), 43u) == 0 &&
                  lv2.Scheduler().ActiveTid() == 2u,
              "P215 SYS_PPU_THREAD_YIELD selects thread via scheduler");

        Lv2Bridge::SetCurrentThreadId(2u);
        st.gpr[3] = 500u; // usec
        CHECK(lv2.HandleSyscall(st, mem.data(), static_cast<uint32_t>(mem.size()), 141u) == 0 &&
                  lv2.Scheduler().GetEntry(2u, e) && e.state == Lv2SchedState::Sleeping,
              "P215 SYS_TIMER_USLEEP marks thread Sleeping in scheduler");

        lv2.HandleSyscall(st, mem.data(), static_cast<uint32_t>(mem.size()), 41u);
        CHECK(lv2.Scheduler().GetEntry(2u, e) && e.state == Lv2SchedState::Exited,
              "P215 SYS_PPU_THREAD_EXIT marks thread Exited in scheduler");
        lv2.Reset();
        CHECK(lv2.Scheduler().RunnableCount() == 0u, "P215 Lv2Bridge Reset clears scheduler");
    }

    // 2. HleModuleRegistry -> HleGcmFifoState & HleSpursScheduler wiring
    {
        HleModuleRegistry hle;
        hle.RegisterCoreModules();
        bool ok = false;
        hle.Invoke("cellGcmSys", 0xDC09357Eu, 2u, 0, 0, 0, ok); // cellGcmSetFlip(buf_id=2)
        CHECK(ok && hle.GcmFifo().PendingFlipCount() == 1u && hle.GcmFifo().FlipStatus() == 1u,
              "P215 cellGcmSetFlip queues into HleGcmFifoState");
        CHECK(hle.Invoke("cellGcmSys", 0x72A577CEu, 0, 0, 0, 0, ok) == 1 && ok,
              "P215 cellGcmGetFlipStatus reports pending flip");
        hle.Invoke("cellGcmSys", 0xB2E761D4u, 0, 0, 0, 0, ok); // cellGcmResetFlipStatus
        CHECK(ok && hle.GcmFifo().PendingFlipCount() == 0u && hle.GcmFifo().FlipStatus() == 0u,
              "P215 cellGcmResetFlipStatus drains HleGcmFifoState flip queue");

        hle.Invoke("cellSpurs", 0xACFC8DBCu, 0, 0, 0, 0, ok); // cellSpursInitialize
        CHECK(ok, "P215 cellSpursInitialize succeeds");
        hle.Invoke("cellSpurs", 0x82275C1Cu, 0, 0, 3u, 0, ok); // cellSpursCreateTaskset(prio=3)
        CHECK(ok && hle.SpursScheduler().WorkloadCount() == 1u,
              "P215 cellSpursCreateTaskset registers workload in HleSpursScheduler");
        hle.Invoke("cellSpurs", 0xCA4C4600u, 0, 0, 0, 0, ok); // cellSpursFinalize
        CHECK(ok && hle.SpursScheduler().WorkloadCount() == 0u,
              "P215 cellSpursFinalize resets HleSpursScheduler");
    }
}

static void test_phase220_audit_fixes() {
    // 1. PpuJitIr SMC invalidation (stw overwriting compiled instruction in same range)
    {
        PpuInterpreter ppu(0x20000u);
        auto w32 = [&](uint32_t addr, uint32_t insn) {
            auto* m = ppu.MemoryData();
            m[addr + 0] = static_cast<uint8_t>((insn >> 24) & 0xFFu);
            m[addr + 1] = static_cast<uint8_t>((insn >> 16) & 0xFFu);
            m[addr + 2] = static_cast<uint8_t>((insn >> 8) & 0xFFu);
            m[addr + 3] = static_cast<uint8_t>(insn & 0xFFu);
        };
        const uint32_t base = 0x1000u;
        // 0x1000: stw r4, 0(r5)   -> opcode 36, rS=4, rA=5, d=0
        // 0x1004: addi r3, r0, 1  -> overwritten to addi r3, r0, 42 (0x3860002A)
        // 0x1008: sc              -> 0x44000002 (halts block)
        w32(base + 0u, (36u << 26) | (4u << 21) | (5u << 16) | 0u);
        w32(base + 4u, (14u << 26) | (3u << 21) | (0u << 16) | 1u);
        w32(base + 8u, 0x44000002u);

        ppu.State().cia = base;
        ppu.State().gpr[3] = 0u;
        ppu.State().gpr[4] = 0x3860002Au; // addi r3, r0, 42
        ppu.State().gpr[5] = base + 4u;

        PpuJitIr jit;
        CHECK(jit.CompileBlock(ppu, base), "P220 PpuJitIr compiles SMC block");
        CHECK(jit.CachedBlockCount() == 1u, "P220 PpuJitIr has 1 cached block before SMC");
        jit.Execute(ppu, 16u);
        CHECK(jit.CachedBlockCount() == 0u, "P220 PpuJitIr invalidates block on stw into code range");
        // Finish executing the overwritten instruction at 0x1004 via interpreter
        ppu.RunBasicBlock(4u);
        CHECK(ppu.State().gpr[3] == 42u, "P220 overwritten instruction executes new value (42)");
    }

    // 2. Lv2Bridge auto-registers main thread (tid=1) when first worker is created
    {
        Lv2Bridge lv2;
        PpuState st{};
        std::vector<uint8_t> mem(0x20000u, 0u);
        st.gpr[3] = 0x1000u;
        st.gpr[4] = 0x4000u;
        st.gpr[5] = 0u;
        st.gpr[6] = 1000u; // same priority as main thread for round-robin
        st.gpr[7] = 0x10000u;
        st.gpr[8] = 1u;
        CHECK(lv2.HandleSyscall(st, mem.data(), static_cast<uint32_t>(mem.size()), 52u) == 0,
              "P220 SYS_PPU_THREAD_CREATE succeeds");
        Lv2SchedEntry main_e, worker_e;
        CHECK(lv2.Scheduler().GetEntry(1u, main_e) && main_e.priority == 1000,
              "P220 main thread tid=1 auto-registered in Lv2PriorityScheduler");
        CHECK(lv2.Scheduler().GetEntry(2u, worker_e) && worker_e.priority == 1000,
              "P220 worker thread tid=2 registered in Lv2PriorityScheduler");
    }
}

static void test_phase225_prx_stubs_and_multithread_sched() {
    // 1. Standard PPC64 `bl stub` -> [sc; blr] HLE trampoline (no r11 = 0xFFFF0000 sentinel)
    PpuInterpreter ppu(0x200000u); // 2 MiB includes HLE stub region [0x1E0000, 0x1F0000)
    HleModuleRegistry hle;
    hle.RegisterCoreModules();

    const uint32_t set_flip_stub = hle.RegisterStub("cellGcmSys", 0xDC09357Eu, ppu.MemoryData(), ppu.MemorySize());
    const uint32_t get_flip_stub = hle.RegisterStub("cellGcmSys", 0x72A577CEu, ppu.MemoryData(), ppu.MemorySize());
    CHECK(set_flip_stub >= HleModuleRegistry::kHleStubBase && get_flip_stub == set_flip_stub + 8u,
          "P225 HLE RegisterStub allocates sequential [sc; blr] trampolines");
    CHECK(hle.RegisterStub("cellGcmSys", 0xDC09357Eu, ppu.MemoryData(), ppu.MemorySize()) == set_flip_stub,
          "P225 HLE RegisterStub reuses existing stub address for same module/NID");

    ppu.SetSyscallHandler([&](PpuState& s, uint64_t /*num*/) -> int64_t {
        if (const auto* stub = hle.FindStubByAddr(s.cia)) {
            bool ok = false;
            return hle.Invoke(stub->module, stub->nid, s.gpr[3], s.gpr[4], s.gpr[5], s.gpr[6], ok);
        }
        return -38;
    });

    auto w32 = [&](uint32_t addr, uint32_t insn) {
        auto* m = ppu.MemoryData();
        m[addr + 0] = static_cast<uint8_t>((insn >> 24) & 0xFFu);
        m[addr + 1] = static_cast<uint8_t>((insn >> 16) & 0xFFu);
        m[addr + 2] = static_cast<uint8_t>((insn >> 8) & 0xFFu);
        m[addr + 3] = static_cast<uint8_t>(insn & 0xFFu);
    };
    auto encode_bl = [](uint32_t from_pc, uint32_t target_pc) -> uint32_t {
        const int32_t rel = static_cast<int32_t>(target_pc) - static_cast<int32_t>(from_pc);
        return (18u << 26) | (static_cast<uint32_t>(rel) & 0x03FFFFFCu) | 1u;
    };

    const uint32_t base = 0x10000u;
    w32(base + 0u, (14u << 26) | (3u << 21) | (0u << 16) | 2u);    // addi r3, r0, 2 (buf_id)
    w32(base + 4u, encode_bl(base + 4u, set_flip_stub));          // bl cellGcmSetFlip
    w32(base + 8u, encode_bl(base + 8u, get_flip_stub));          // bl cellGcmGetFlipStatus
    w32(base + 12u, (14u << 26) | (20u << 21) | (3u << 16) | 0u); // addi r20, r3, 0
    w32(base + 16u, 0x00000000u);                                 // stop

    ppu.State().cia = base;
    ppu.State().gpr[11] = 0x1234u; // unrelated r11 value to prove sentinel is NOT used
    ppu.Run(32u);
    CHECK(ppu.State().gpr[20] == 1u, "P225 bl-stub HLE call works without r11=0xFFFF0000");

    // 2. Symbol-to-NID lookup works for PRX auto-resolution
    std::string out_mod;
    uint32_t out_nid = 0;
    CHECK(hle.FindBySymbolName("cellGcmSetFlip", out_mod, out_nid) &&
              out_mod == "cellGcmSys" && out_nid == 0xDC09357Eu,
          "P225 FindBySymbolName resolves cellGcmSetFlip");
    hle.Clear();
    CHECK(hle.StubCount() == 0u, "P225 HleModuleRegistry::Clear resets stub table");
}

static void test_phase230_five_pillars() {
    // 1. 256MB XDR + 256MB GDDR3 lazy-paged RSX VRAM pool & address translator
    {
        RsxVramPool vram;
        CHECK(vram.TotalSize() == 256u * 1024u * 1024u, "P230 RsxVramPool exposes full 256 MiB");
        uint32_t val = 0xDEADBEEFu;
        CHECK(vram.ReadBe32(0x0FFFF000u, val) && val == 0u && vram.AllocatedPageCount() == 0u,
              "P230 reading untouched VRAM page returns 0 without allocating");
        CHECK(vram.WriteBe32(0x0FFFF000u, 0xCAFEBABEu) && vram.AllocatedPageCount() == 1u,
              "P230 writing near top of 256 MiB VRAM lazily allocates only 1 MiB page");
        CHECK(vram.ReadBe32(0x0FFFF000u, val) && val == 0xCAFEBABEu,
              "P230 VRAM round-trip read matches written value");
        vram.Clear();
        CHECK(vram.AllocatedPageCount() == 0u, "P230 RsxVramPool::Clear releases all pages");

        Ps3AddressTranslator xlat;
        uint32_t off = 0;
        bool is_local = false;
        CHECK(xlat.AddressToOffset(kPs3RsxLocalBase + 0x12340u, off, is_local) &&
                  is_local && off == 0x12340u,
              "P230 AddressToOffset maps RSX local VRAM 0xC0000000+");
        CHECK(xlat.MapMainMemory(0x01000000u, 0x00100000u, 0x00200000u) &&
                  xlat.AddressToOffset(0x01005000u, off, is_local) &&
                  !is_local && off == 0x00105000u,
              "P230 AddressToOffset maps main RAM via cellGcmMapMainMemory");
    }

    // 2. Expanded NV4097 FP shader opcodes (SUB, ABS, NRM, DDX, DDY, SFL, STR, PK4UB, UP4UB)
    {
        rsx::RsxShaderTranslator tr;
        std::vector<uint32_t> fp;
        auto push_fp = [&](uint32_t op, uint32_t dst, bool end) {
            fp.push_back((op << 24) | ((dst & 0x3Fu) << 1) | (0xFu << 9) | (end ? 1u : 0u));
            fp.push_back((1u << 0) | (0u << 2) | (0xE4u << 9)); // input 0 .xyzw
            fp.push_back((1u << 0) | (1u << 2) | (0xE4u << 9)); // input 1 .xyzw
            fp.push_back(0u);
        };
        push_fp(0x08u, 1u, false); // SUB
        push_fp(0x32u, 2u, false); // ABS
        push_fp(0x31u, 3u, false); // NRM
        push_fp(0x24u, 4u, false); // DDX
        push_fp(0x27u, 5u, false); // DDY
        push_fp(0x14u, 6u, false); // SFL
        push_fp(0x15u, 7u, false); // STR
        push_fp(0x2Eu, 8u, false); // PK4UB
        push_fp(0x2Fu, 0u, true);  // UP4UB -> out
        const auto res = tr.TranslateRawFragmentProgram(fp);
        CHECK(res.errors.empty() &&
                  res.wgsl.find("normalize(") != std::string::npos &&
                  res.wgsl.find("dpdx(") != std::string::npos &&
                  res.wgsl.find("dpdy(") != std::string::npos &&
                  res.wgsl.find("pack4x8unorm(") != std::string::npos &&
                  res.wgsl.find("unpack4x8unorm(") != std::string::npos,
              "P230 expanded NV4097 FP ops translate cleanly to WGSL");
    }

    // 3. Expanded PS3 GCM texture formats
    {
        uint8_t dst[4] = {};
        const uint8_t a1r5g5b5[2] = {0xFCu, 0x00u}; // A=1, R=31, G=0, B=0
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::A1R5G5B5, a1r5g5b5, dst, 1u, 1u) &&
                  dst[0] == 255u && dst[1] == 0u && dst[2] == 0u && dst[3] == 255u,
              "P230 A1R5G5B5 decodes to RGBA8");
        const uint8_t a4r4g4b4[2] = {0xF0u, 0xF0u}; // A=15, R=0, G=15, B=0
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::A4R4G4B4, a4r4g4b4, dst, 1u, 1u) &&
                  dst[0] == 0u && dst[1] == 255u && dst[2] == 0u && dst[3] == 255u,
              "P230 A4R4G4B4 decodes to RGBA8");
        const uint8_t r5g5b5a1[2] = {0x00u, 0x3Fu}; // R=0, G=0, B=31, A=1
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::R5G5B5A1, r5g5b5a1, dst, 1u, 1u) &&
                  dst[0] == 0u && dst[1] == 0u && dst[2] == 255u && dst[3] == 255u,
              "P230 R5G5B5A1 decodes to RGBA8");
        const uint8_t a8b8g8r8[4] = {0xAAu, 0x11u, 0x22u, 0x33u};
        CHECK(rsx::RsxTextureManager::DecodeToRgba8(rsx::RsxTextureFormat::A8B8G8R8, a8b8g8r8, dst, 1u, 1u) &&
                  dst[0] == 0x33u && dst[1] == 0x22u && dst[2] == 0x11u && dst[3] == 0xAAu,
              "P230 A8B8G8R8 decodes to RGBA8");
        rsx::RsxTextureManager tm;
        tm.RegisterTexture(0x1000u, 4u, 4u, 1u, rsx::RsxTextureFormat::D16, 1u);
        tm.RegisterTexture(0x2000u, 4u, 4u, 1u, rsx::RsxTextureFormat::X32_FLOAT, 1u);
        CHECK(tm.EnsureUploaded(0x1000u, 1u, false) && tm.Find(0x1000u)->webgpu_format == "depth16unorm" &&
                  tm.EnsureUploaded(0x2000u, 1u, false) && tm.Find(0x2000u)->webgpu_format == "r32float",
              "P230 D16 and X32_FLOAT map to correct WebGPU formats");
    }

    // 4. Real SPU job execution through HleSpursScheduler::DispatchNextJob()
    {
        std::vector<uint8_t> main_mem(0x10000u, 0u);
        // SPU stop 0x2100 instruction (opcode 0x000 << 21 | 0x2100) big-endian at main_mem[0x1000]
        const uint32_t stop_insn = 0x00002100u;
        main_mem[0x1000u + 0u] = static_cast<uint8_t>((stop_insn >> 24) & 0xFFu);
        main_mem[0x1000u + 1u] = static_cast<uint8_t>((stop_insn >> 16) & 0xFFu);
        main_mem[0x1000u + 2u] = static_cast<uint8_t>((stop_insn >> 8) & 0xFFu);
        main_mem[0x1000u + 3u] = static_cast<uint8_t>(stop_insn & 0xFFu);

        SpuInterpreter spu;
        HleSpursScheduler spurs;
        const uint32_t wid = spurs.AddWorkload("real_spu_job", 2u);
        CHECK(spurs.SetJobImage(wid, 0x1000u, 4u, 0x100u, 0x100u, 0x55AAu),
              "P230 SPURS SetJobImage succeeds");
        spurs.SignalReady(wid, 1u);
        uint32_t stop_code = 0u;
        const uint32_t ran_id = spurs.DispatchNextJob(spu, main_mem.data(),
                                                      static_cast<uint32_t>(main_mem.size()), 16u, stop_code);
        CHECK(ran_id == wid && stop_code == 0x2100u && spu.State().gpr[3].u32[0] == 0x55AAu,
              "P230 SPURS DispatchNextJob loads and executes real SPU job binary in 256 KiB LS");
    }

    // 5. Expanded cell* HLE registry (>= 175 unique NIDs)
    {
        HleModuleRegistry hle;
        hle.RegisterCoreModules();
        CHECK(hle.RegisteredCount() >= 175u, "P230 HleModuleRegistry registers >= 175 unique PS3 NIDs");
    }
}

static void test_phase235_nv4097_control_flow() {
    rsx::RsxShaderTranslator tr;
    auto push_fp = [](std::vector<uint32_t>& fp, uint32_t op, uint32_t dst, bool end) {
        fp.push_back((op << 24) | ((dst & 0x3Fu) << 1) | (0xFu << 9) | (end ? 1u : 0u));
        fp.push_back((1u << 0) | (0u << 2) | (0xE4u << 9)); // input 0 .xyzw
        fp.push_back((1u << 0) | (1u << 2) | (0xE4u << 9)); // input 1 .xyzw
        fp.push_back(0u);
    };

    // 1. Valid nested LOOP -> IF -> BRK -> ELSE -> CONT -> ENDIF -> ENDLOOP -> RET
    std::vector<uint32_t> fp;
    push_fp(fp, 0x37u, 0u, false); // LOOP
    push_fp(fp, 0x34u, 0u, false); //   IF
    push_fp(fp, 0x3Bu, 0u, false); //     BRK
    push_fp(fp, 0x35u, 0u, false); //   ELSE
    push_fp(fp, 0x3Cu, 0u, false); //     CONT
    push_fp(fp, 0x36u, 0u, false); //   ENDIF
    push_fp(fp, 0x38u, 0u, false); // ENDLOOP
    push_fp(fp, 0x39u, 0u, false); // REP
    push_fp(fp, 0x01u, 0u, false); //   MOV out, in0
    push_fp(fp, 0x3Au, 0u, false); // ENDREP
    push_fp(fp, 0x3Du, 0u, true);  // RET
    const auto ok_res = tr.TranslateRawFragmentProgram(fp);
    CHECK(ok_res.errors.empty() &&
              ok_res.wgsl.find("for (var _loop_0") != std::string::npos &&
              ok_res.wgsl.find("for (var _rep_1") != std::string::npos &&
              ok_res.wgsl.find("break;") != std::string::npos &&
              ok_res.wgsl.find("continue;") != std::string::npos &&
              ok_res.wgsl.find("} else {") != std::string::npos &&
              ok_res.wgsl.find("return out;") != std::string::npos,
          "P235 nested NV4097 FP control flow translates cleanly to structured WGSL");

    // 2. Malformed control flow reports errors instead of emitting broken WGSL
    std::vector<uint32_t> bad_brk;
    push_fp(bad_brk, 0x3Bu, 0u, true); // BRK outside loop
    CHECK(!tr.TranslateRawFragmentProgram(bad_brk).errors.empty(),
          "P235 BRK outside LOOP/REP reports error");

    std::vector<uint32_t> bad_unclosed;
    push_fp(bad_unclosed, 0x34u, 0u, true); // unclosed IF
    CHECK(!tr.TranslateRawFragmentProgram(bad_unclosed).errors.empty(),
          "P235 unclosed IF reports error");

    std::vector<uint32_t> bad_endif;
    push_fp(bad_endif, 0x36u, 0u, true); // stray ENDIF
    CHECK(!tr.TranslateRawFragmentProgram(bad_endif).errors.empty(),
          "P235 stray ENDIF reports error");
}

int main() {
    auto caps = QueryRuntimeCapabilities();
    std::printf("=== rpcs3-wasm C++ Unit Tests ===\n");
    std::printf("Runtime: SIMD128=%s Pthreads=%s Cores=%u\n",
                caps.wasm_simd128 ? "ON" : "OFF",
                caps.wasm_pthreads ? "ON" : "OFF",
                caps.hardware_concurrency);

    test_endianness();
    test_memory_budget();
    test_ppu_interpreter();
    test_spu_interpreter();
    test_rsx_webgpu_backend();
    test_audio_input_lv2();
    test_phase2_ppu_spu_elf_lv2();
    test_phase4_parity_and_lv2_threads();
    test_phase5_event_ports_and_rsx_diagnostics();
    test_phase6_vfs_stat_lseek_unlink();
    test_phase7_upstream_fp_spu_and_threads();
    test_phase7b_lv2_deadlock_prio_and_rsx_bridge();
    test_phase8_lv2_blocking_sync_and_audio_tone();
    test_phase9_guest_ppu_threads_and_shared_mem();
    test_phase10_prx_hle_and_spu_groups();
    test_phase12_spu_thread_groups_and_mfc();
    test_phase13_full_runtime_integration();
    test_phase14_prx_guest_exec_and_spu_atomics();
    test_phase15_opcode_parity_and_fpu_boundaries();
    test_phase16_lmw_stmw_and_spu_carry();
    test_phase17_div_overflow_and_spu_qshift();
    test_phase18_ppu_oe_overflow();
    test_phase19_traps_and_string_ls();
    test_phase20_prx_cross_module_imports();
    test_phase21_prx_rel24_stub_patching_and_fpscr_rn();
    test_phase22_spu_control_word_masks();
    test_phase23_cache_msr_and_spu_sync_halt();
    test_phase25_spu_rot_shift_halfword_and_stopd();
    test_phase26_vmx_vscr_and_spu_ri10();
    test_phase27_vmx_minmax_sub_and_spu_imm_logic();
    test_phase28_vmx_wrap_merge_and_spu_half_cmp();
    test_phase29_vmx_cmp_splat_shift_and_fixes();
    test_phase30_vmx_perm_rot_sra_and_spu_mpy();
    test_phase31_vmx_vcmpgt();
    test_phase32_vmx_fp_estimates();
    test_phase33_vmx_pack_unpack();
    test_phase34_vmx_logic_sel_and_pack_shift();
    test_phase35_vmx_fp_round_convert();
    test_phase36_spu_op11_expansion();
    test_phase37_spu_channels_mfc();
    test_phase38_spu_double_fp_fpscr();
    test_phase39_ppu_thread_sync_expansion();
    test_phase40_lv2_syscall_expansion();
    test_phase41_prx_reloc_expansion();
    test_phase42_hle_core_modules();
    test_phase43_rsx_nv4097_expansion();
    test_phase44_webgpu_pipeline_key();
    test_phase45_shader_translator_ops();
    test_phase46_input_bridge_expansion();
    test_phase47_browser_stability_budget();
    test_phase48_multi_elf_integration();
    test_phase49_perf_and_cache_tuning();
    test_phase51_spu_op11_complete();
    test_phase52_ppu_context_switch();
    test_phase53_spu_mfc_dma_expansion();
    test_phase54_lv2_virtual_memory();
    test_phase55_vfs_dirs_and_savedata();
    test_phase56_prx_symbol_resolution();
    test_phase57_hle_library_expansion();
    test_phase58_rsx_texture_depth_blend();
    test_phase59_webgpu_pipeline_integration();
    test_phase60_multi_homebrew_integration();
    test_phase61_spu_audit_and_ops();
    test_phase62_spu_dma_list_stall_and_sndsig();
    test_phase63_lv2_ppu_context_table();
    test_phase64_lv2_mmapper_and_container_alloc();
    test_phase65_vfs_savedata_roundtrip();
    test_phase66_prx_diagnostics();
    test_phase67_hle_fs_game_resc();
    test_phase68_shader_tex_ops();
    test_phase69_webgpu_audio_input_integration();
    test_phase70_comprehensive_homebrew_e2e();
    test_phase71_spu_complete_tables();
    test_phase72_ppu_float_update_ls();
    test_phase73_lv2_process_and_timebase();
    test_phase74_hle_psl1ght_nids();
    test_phase75_rsx_render_state_compat();
    test_phase76_ppu_indexed_float_ls();
    test_phase77_ppu_carry_and_fpscr();
    test_phase78_hle_media_net_savedata();
    test_phase79_rsx_vertex_fog_pipeline_key();
    test_phase81_stateful_hle_lifecycles();
    test_phase82_ppu_sradi_srad_mfocrf_rldcl();
    test_phase83_rsx_shader_ops_and_modifiers();
    test_phase84_lv2_prx_hle_stateful_e2e();
    test_phase86_ppu_indexed_integer_ls();
    test_phase87_lv2_timer_and_lwmutex();
    test_phase88_hle_spurs_sync_fs_prx();
    test_phase89_rsx_stencil_and_blend_color();
    test_phase91_ppu_mulhd_adde_subfe();
    test_phase92_pipeline_key_stencil();
    test_phase93_hle_dialogs_cache_gcm();
    test_phase94_elf_prx_hardening();
    test_phase101_ppu_fp_and_int_ls();
    test_phase102_lv2_rwlock_and_event_flag();
    test_phase103_hle_100_nids();
    test_phase104_rsx_depth_bounds_and_two_sided_stencil();
    test_phase106_ppu_mftb_vrsave_sync();
    test_phase107_lv2_time_and_prx();
    test_phase108_hle_130_nids_and_trophy();
    test_phase109_rsx_pipeline_key_and_deswizzle();
    test_phase111_dxt1_pvr_reservation_timer_gcm();
    test_phase116_dxt23_dxt45_and_atomic_res();
    test_phase121_spu_dec_sigmode_and_rsx_mips();
    test_phase130_ppu_fpscr_exceptions_and_mtfsb();
    test_phase135_png_ihdr_crc_and_ppu_hot_bb();
    test_phase140_jpeg_sof_and_spu_hot_bb();
    test_phase145_font_raster_and_ppu_run_bb();
    test_phase150_text_blitter_and_spu_run_bb();
    test_phase155_bmp_decoder_and_media_nids();
    test_phase160_tga_decoder_and_150_nids();
    test_phase165_dds_container_decoder();
    test_phase170_phase_c_close();
    test_phase175_conformance_audit();
    test_phase180_audio_volume_and_lru_eviction();
    test_phase190_input_and_pipeline_cache_conformance();
    test_phase200_final_architecture_audit();
    test_phase205_iso9660_loader();
    test_phase210_four_pillars();
    test_phase215_full_path_integration();
    test_phase220_audit_fixes();
    test_phase225_prx_stubs_and_multithread_sched();
    test_phase230_five_pillars();
    test_phase235_nv4097_control_flow();
    run_cpu_benchmarks();

    std::printf("Results: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
