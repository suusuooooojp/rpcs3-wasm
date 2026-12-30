#include "audio/audio_bridge.h"
#include "cpu/ppu_interpreter.h"
#include "cpu/ppu_jit_ir.h"
#include "cpu/spu_interpreter.h"
#include "graphics/rsx_webgpu/rsx_webgpu.h"
#include "input/input_bridge.h"
#include "loader/elf_loader.h"
#include "loader/iso9660_loader.h"
#include "loader/prx_loader.h"
#include "lv2/lv2_bridge.h"
#include "platform/memory_budget.h"
#include "platform/platform_runtime.h"
#include "platform/ps3_memory_map.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define WASM_EXPORT extern "C"
#endif

namespace {

struct EmulatorInstance {
    std::unique_ptr<rpcs3_wasm::PpuInterpreter> ppu;
    std::unique_ptr<rpcs3_wasm::PpuJitIr> ppu_jit;
    std::unique_ptr<rpcs3_wasm::SpuInterpreter> spu;
    std::unique_ptr<rpcs3_wasm::rsx::RsxWebGpuBackend> rsx;
    std::unique_ptr<rpcs3_wasm::AudioBridge> audio;
    std::unique_ptr<rpcs3_wasm::InputBridge> input;
    std::unique_ptr<rpcs3_wasm::Lv2Bridge> lv2;
    std::unique_ptr<rpcs3_wasm::PrxLoader> prx;
    std::unique_ptr<rpcs3_wasm::HleModuleRegistry> hle;
    std::unique_ptr<rpcs3_wasm::RsxVramPool> rsx_vram;
    std::unique_ptr<rpcs3_wasm::Ps3AddressTranslator> addr_map;
    std::string last_wgsl;
    std::string last_tty;
    std::string last_error;
    uint64_t sched_clock_us = 0;
    bool initialized = false;
};

EmulatorInstance& GetInstance() {
    static EmulatorInstance inst;
    return inst;
}

int64_t DispatchGuestSyscall(EmulatorInstance& inst, rpcs3_wasm::PpuState& s,
                             uint8_t* mem, uint32_t mem_size, uint64_t num) {
    // PRX import trampoline stub (`bl stub`): [sc; blr] with standard PPC64 ABI args in r3..r6.
    // No r11 = 0xFFFF0000 sentinel required.
    if (inst.hle) {
        if (const auto* stub = inst.hle->FindStubByAddr(s.cia)) {
            bool resolved = false;
            const int64_t ret = inst.hle->Invoke(
                stub->module, stub->nid,
                s.gpr[3], s.gpr[4], s.gpr[5], s.gpr[6], resolved);
            return resolved ? ret : -38LL; // CELL_ENOSYS
        }
    }
    // Dedicated guest -> HLE NID bridge syscall: r11=0xFFFF0000, r3=mod_name_ptr, r4=nid, r5..r8=args
    if (num == 0xFFFF0000ULL && inst.hle && mem) {
        const uint32_t name_addr = static_cast<uint32_t>(s.gpr[3]);
        std::string mod_name;
        for (uint32_t i = 0; i < 128u && (name_addr + i) < mem_size; ++i) {
            const char ch = static_cast<char>(mem[name_addr + i]);
            if (ch == '\0') break;
            mod_name.push_back(ch);
        }
        bool resolved = false;
        const int64_t ret = inst.hle->Invoke(
            mod_name, static_cast<uint32_t>(s.gpr[4]),
            s.gpr[5], s.gpr[6], s.gpr[7], s.gpr[8], resolved);
        return resolved ? ret : -38LL; // CELL_ENOSYS
    }
    return inst.lv2->HandleSyscall(s, mem, mem_size, num);
}

} // namespace

WASM_EXPORT int rpcs3_wasm_init(uint32_t main_mem_bytes, int webgpu_available) {
    auto& inst = GetInstance();
    if (inst.initialized) {
        return 0;
    }
    rpcs3_wasm::MemoryBudget::Instance().Reset();
    inst.ppu = std::make_unique<rpcs3_wasm::PpuInterpreter>(main_mem_bytes ? main_mem_bytes : 4u * 1024u * 1024u);
    inst.ppu_jit = std::make_unique<rpcs3_wasm::PpuJitIr>();
    inst.spu = std::make_unique<rpcs3_wasm::SpuInterpreter>();
    inst.spu->AttachMainMemory(inst.ppu->MemoryData(), inst.ppu->MemorySize());
    inst.rsx = std::make_unique<rpcs3_wasm::rsx::RsxWebGpuBackend>();
    inst.audio = std::make_unique<rpcs3_wasm::AudioBridge>();
    inst.input = std::make_unique<rpcs3_wasm::InputBridge>();
    inst.lv2 = std::make_unique<rpcs3_wasm::Lv2Bridge>();
    inst.prx = std::make_unique<rpcs3_wasm::PrxLoader>();
    inst.hle = std::make_unique<rpcs3_wasm::HleModuleRegistry>();
    inst.hle->RegisterCoreModules();
    inst.rsx_vram = std::make_unique<rpcs3_wasm::RsxVramPool>();
    inst.addr_map = std::make_unique<rpcs3_wasm::Ps3AddressTranslator>();

    inst.lv2->SetTtyCallback([&inst](const std::string& msg) {
        inst.last_tty += msg;
        if (inst.last_tty.size() > 65536) {
            inst.last_tty.erase(0, inst.last_tty.size() - 32768);
        }
    });

    inst.ppu->SetSyscallHandler([&inst](rpcs3_wasm::PpuState& s, uint64_t num) -> int64_t {
        return DispatchGuestSyscall(inst, s, inst.ppu->MemoryData(), inst.ppu->MemorySize(), num);
    });

    inst.lv2->SetGuestThreadRunner([&inst](uint64_t tid, uint64_t entry, uint64_t arg,
                                           uint32_t stack_top, uint8_t* mem, uint32_t mem_size) -> uint64_t {
        rpcs3_wasm::PpuInterpreter thread_ppu(0);
        thread_ppu.AttachExternalMemory(mem, mem_size);
        thread_ppu.State().cia = static_cast<uint32_t>(entry);
        thread_ppu.State().gpr[1] = stack_top;
        thread_ppu.State().gpr[3] = arg;
        thread_ppu.SetSyscallHandler([&inst, mem, mem_size, tid](rpcs3_wasm::PpuState& s, uint64_t num) -> int64_t {
            rpcs3_wasm::Lv2Bridge::SetCurrentThreadId(tid);
            return DispatchGuestSyscall(inst, s, mem, mem_size, num);
        });
        thread_ppu.Run(1'000'000ULL);
        return thread_ppu.State().trap_reason == rpcs3_wasm::PpuTrapReason::Halted
            ? static_cast<uint64_t>(thread_ppu.State().trap_info)
            : thread_ppu.State().gpr[3];
    });

    rpcs3_wasm::rsx::RsxCapabilityReport caps;
    caps.webgpu_available = (webgpu_available != 0);
    inst.rsx->Initialize(caps);

    inst.initialized = true;
    return 0;
}

WASM_EXPORT int rpcs3_wasm_init_ps3_256mb(int webgpu_available) {
    return rpcs3_wasm_init(rpcs3_wasm::kPs3MainRamSize, webgpu_available);
}

WASM_EXPORT uint32_t rpcs3_wasm_get_main_ram_size() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.ppu) return 0;
    return inst.ppu->MemorySize();
}

WASM_EXPORT uint32_t rpcs3_wasm_get_rsx_vram_size() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.rsx_vram) return 0;
    return inst.rsx_vram->TotalSize();
}

WASM_EXPORT int rpcs3_wasm_rsx_vram_write_be32(uint32_t offset, uint32_t value) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.rsx_vram) return -1;
    return inst.rsx_vram->WriteBe32(offset, value) ? 0 : -1;
}

WASM_EXPORT uint32_t rpcs3_wasm_rsx_vram_read_be32(uint32_t offset) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.rsx_vram) return 0;
    uint32_t out = 0;
    return inst.rsx_vram->ReadBe32(offset, out) ? out : 0;
}

WASM_EXPORT void rpcs3_wasm_reset() {
    auto& inst = GetInstance();
    if (!inst.initialized) return;
    inst.ppu->Reset();
    if (inst.ppu_jit) inst.ppu_jit->Clear();
    inst.spu->Reset();
    inst.rsx->Reset();
    inst.audio->Clear();
    inst.input->DisconnectAll();
    inst.lv2->Reset();
    inst.prx->Clear();
    inst.hle->Clear();
    inst.hle->RegisterCoreModules();
    if (inst.rsx_vram) inst.rsx_vram->Clear();
    if (inst.addr_map) inst.addr_map->Reset();
    inst.sched_clock_us = 0;
    inst.last_tty.clear();
}

WASM_EXPORT uint64_t rpcs3_wasm_get_memory_limit_bytes() {
    return rpcs3_wasm::kMemoryLimitBytes;
}

WASM_EXPORT uint64_t rpcs3_wasm_get_total_tracked_bytes() {
    return rpcs3_wasm::MemoryBudget::Instance().TotalTrackedBytes();
}

WASM_EXPORT uint32_t rpcs3_wasm_get_memory_status() {
    return static_cast<uint32_t>(rpcs3_wasm::MemoryBudget::Instance().GetStatus());
}

WASM_EXPORT void rpcs3_wasm_report_js_bytes(uint64_t bytes) {
    rpcs3_wasm::MemoryBudget::Instance().SetObservedBytes(
        rpcs3_wasm::MemoryCategory::JavaScript, bytes);
}

WASM_EXPORT uint64_t rpcs3_wasm_get_wasm_heap_bytes() {
    return rpcs3_wasm::QueryWasmLinearMemoryBytes();
}

WASM_EXPORT uint32_t rpcs3_wasm_get_runtime_flags() {
    const auto caps = rpcs3_wasm::QueryRuntimeCapabilities();
    uint32_t flags = 0;
    if (caps.wasm_simd128) flags |= (1u << 0);
    if (caps.wasm_pthreads) flags |= (1u << 1);
    if (caps.cross_origin_isolated) flags |= (1u << 2);
    return flags;
}

WASM_EXPORT uint32_t rpcs3_wasm_get_hw_concurrency() {
    return rpcs3_wasm::QueryRuntimeCapabilities().hardware_concurrency;
}

WASM_EXPORT uint64_t rpcs3_wasm_step_ppu(uint64_t max_insns) {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    uint64_t total = 0;
    while (total < max_insns) {
        auto* sched = inst.lv2 ? &inst.lv2->Scheduler() : nullptr;
        const bool has_sched = sched && (sched->RunnableCount() > 0 || sched->ActiveTid() != 0);
        const uint64_t remaining = max_insns - total;
        const uint64_t slice = has_sched ? std::min<uint64_t>(remaining, 1024) : remaining;
        const uint64_t prev_tid = has_sched
            ? (sched->ActiveTid() != 0 ? sched->ActiveTid() : rpcs3_wasm::Lv2Bridge::CurrentThreadId())
            : 0;

        const uint32_t entry_pc = inst.ppu->State().cia;
        uint64_t ran = 0;
        if (inst.ppu_jit &&
            inst.ppu->BasicBlockHitCount(entry_pc) >= rpcs3_wasm::PpuInterpreter::kHotBlockThreshold) {
            ran = inst.ppu_jit->Execute(*inst.ppu, slice);
        } else {
            ran = inst.ppu->RunBasicBlock(slice);
        }
        total += ran;

        bool switched = false;
        const bool sched_now = sched && (has_sched || sched->RunnableCount() > 0 || sched->ActiveTid() != 0);
        if (sched_now) {
            const uint64_t effective_prev = prev_tid != 0 ? prev_tid : rpcs3_wasm::Lv2Bridge::CurrentThreadId();
            const uint64_t elapsed = ran > 0 ? ran : 1;
            inst.sched_clock_us += elapsed;
            const uint64_t next_tid = sched->Tick(inst.sched_clock_us, elapsed);
            if (next_tid != 0 && next_tid != effective_prev) {
                sched->SwitchContext(effective_prev, next_tid, inst.ppu->State());
                rpcs3_wasm::Lv2Bridge::SetCurrentThreadId(next_tid);
                switched = true;
            }
        }
        if (switched) {
            continue;
        }

        const auto trap = inst.ppu->State().trap_reason;
        if (trap == rpcs3_wasm::PpuTrapReason::Halted ||
            trap == rpcs3_wasm::PpuTrapReason::TrapInstruction ||
            trap == rpcs3_wasm::PpuTrapReason::UnimplementedOpcode ||
            trap == rpcs3_wasm::PpuTrapReason::MemoryFault ||
            ran == 0) {
            break;
        }
    }
    return total;
}

WASM_EXPORT uint64_t rpcs3_wasm_step_spu(uint64_t max_insns) {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    uint64_t total = 0;
    while (total < max_insns) {
        const uint64_t ran = inst.spu->RunBasicBlock(max_insns - total);
        total += ran;
        const auto stop = inst.spu->State().stop_reason;
        if (stop == rpcs3_wasm::SpuStopReason::StopSignal ||
            stop == rpcs3_wasm::SpuStopReason::UnimplementedOpcode ||
            stop == rpcs3_wasm::SpuStopReason::DmaFault ||
            ran == 0) {
            break;
        }
    }
    return total;
}

WASM_EXPORT uint64_t rpcs3_wasm_ppu_get_gpr(uint32_t idx) {
    auto& inst = GetInstance();
    if (!inst.initialized || idx >= 32) return 0;
    return inst.ppu->State().gpr[idx];
}

WASM_EXPORT uint32_t rpcs3_wasm_ppu_get_cia() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return inst.ppu->State().cia;
}

WASM_EXPORT uint32_t rpcs3_wasm_ppu_get_trap_reason() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return static_cast<uint32_t>(inst.ppu->State().trap_reason);
}

WASM_EXPORT uint32_t rpcs3_wasm_ppu_get_trap_info() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return inst.ppu->State().trap_info;
}

WASM_EXPORT uint64_t rpcs3_wasm_ppu_get_jit_insns() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.ppu_jit) return 0;
    return inst.ppu_jit->Stats().jit_insns_executed;
}

WASM_EXPORT uint32_t rpcs3_wasm_ppu_get_jit_blocks() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.ppu_jit) return 0;
    return static_cast<uint32_t>(inst.ppu_jit->CachedBlockCount());
}

WASM_EXPORT int rpcs3_wasm_ppu_write_be32(uint32_t addr, uint32_t value) {
    auto& inst = GetInstance();
    if (!inst.initialized) return -1;
    if (inst.ppu_jit) inst.ppu_jit->InvalidateRange(addr, 4u);
    return inst.ppu->WriteBe32(addr, value) ? 0 : -1;
}

WASM_EXPORT uint32_t rpcs3_wasm_ppu_read_be32(uint32_t addr) {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    uint32_t out = 0;
    inst.ppu->ReadBe32(addr, out);
    return out;
}

WASM_EXPORT void rpcs3_wasm_update_pad(uint32_t pad_idx, int connected, uint32_t buttons,
                                       uint32_t lx, uint32_t ly, uint32_t rx, uint32_t ry,
                                       uint32_t l2, uint32_t r2, int rumble_supported) {
    auto& inst = GetInstance();
    if (!inst.initialized) return;
    rpcs3_wasm::PadState st;
    st.connected = (connected != 0);
    st.rumble_supported = (rumble_supported != 0);
    st.buttons = buttons;
    st.lx = static_cast<uint8_t>(lx & 0xFFu);
    st.ly = static_cast<uint8_t>(ly & 0xFFu);
    st.rx = static_cast<uint8_t>(rx & 0xFFu);
    st.ry = static_cast<uint8_t>(ry & 0xFFu);
    st.l2 = static_cast<uint8_t>(l2 & 0xFFu);
    st.r2 = static_cast<uint8_t>(r2 & 0xFFu);
    inst.input->UpdatePad(pad_idx, st);
}

WASM_EXPORT const char* rpcs3_wasm_get_default_vertex_wgsl() {
    auto& inst = GetInstance();
    if (!inst.initialized) return "";
    inst.last_wgsl = inst.rsx->Shaders().GetDefaultVertexShader().wgsl;
    return inst.last_wgsl.c_str();
}

WASM_EXPORT const char* rpcs3_wasm_get_default_fragment_wgsl() {
    auto& inst = GetInstance();
    if (!inst.initialized) return "";
    inst.last_wgsl = inst.rsx->Shaders().GetDefaultFragmentShader().wgsl;
    return inst.last_wgsl.c_str();
}

WASM_EXPORT uint64_t rpcs3_wasm_rsx_end_frame() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return inst.rsx->EndFrame();
}

WASM_EXPORT int rpcs3_wasm_load_elf(const uint8_t* data, uint32_t size) {
    auto& inst = GetInstance();
    if (!inst.initialized) {
        inst.last_error = "Emulator not initialized.";
        return -1;
    }
    inst.last_error.clear();
    inst.ppu->Reset();
    if (inst.ppu_jit) inst.ppu_jit->Clear();
    inst.lv2->Reset();
    inst.sched_clock_us = 0;
    if (inst.hle) inst.hle->ReemitStubs(inst.ppu->MemoryData(), inst.ppu->MemorySize());
    const auto res = rpcs3_wasm::Elf64Loader::LoadIntoPpu(*inst.ppu, data, size);
    if (!res.success) {
        inst.last_error = res.error;
        return res.is_encrypted_self ? -2 : -1;
    }
    return 0;
}

WASM_EXPORT int rpcs3_wasm_load_iso(const uint8_t* data, uint32_t size) {
    auto& inst = GetInstance();
    if (!inst.initialized) {
        inst.last_error = "Emulator not initialized.";
        return -1;
    }
    inst.last_error.clear();
    inst.ppu->Reset();
    if (inst.ppu_jit) inst.ppu_jit->Clear();
    inst.lv2->Reset();
    inst.sched_clock_us = 0;
    if (inst.hle) inst.hle->ReemitStubs(inst.ppu->MemoryData(), inst.ppu->MemorySize());

    rpcs3_wasm::Iso9660Reader reader;
    if (!reader.Parse(data, size, &inst.last_error)) {
        return -1;
    }

    // Mount small files from the ISO under /dev_bdvd/ (capped for browser memory safety)
    constexpr size_t kMaxAutoMountFileBytes = 16u * 1024u * 1024u;
    constexpr size_t kMaxAutoMountTotalBytes = 64u * 1024u * 1024u;
    size_t mounted_bytes = 0;
    std::vector<uint8_t> buf;
    for (const auto& entry : reader.Entries()) {
        if (entry.is_dir || entry.size > kMaxAutoMountFileBytes) continue;
        if (mounted_bytes + entry.size > kMaxAutoMountTotalBytes) break;
        if (reader.ReadFile(entry, buf, kMaxAutoMountFileBytes)) {
            inst.lv2->MountFile("/dev_bdvd/" + entry.path, buf);
            mounted_bytes += buf.size();
        }
    }

    const auto res = rpcs3_wasm::Iso9660Reader::LoadBootElfIntoPpu(*inst.ppu, data, size);
    if (!res.success) {
        inst.last_error = res.error;
        if (res.is_encrypted_self) return -2;
        if (res.boot_file_not_found) return -3;
        return -1;
    }
    return 0;
}

WASM_EXPORT int rpcs3_wasm_load_prx(const uint8_t* data, uint32_t size, uint32_t load_base) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.prx) {
        inst.last_error = "Emulator not initialized.";
        return -1;
    }
    inst.last_error.clear();
    const auto res = inst.prx->LoadModule(
        inst.ppu->MemoryData(), inst.ppu->MemorySize(), load_base, data, size);
    if (!res.success) {
        inst.last_error = res.error;
        return res.is_encrypted_self ? -2 : -1;
    }
    if (inst.hle) {
        inst.prx->ResolveImportsWithHle(
            res.handle, *inst.hle, inst.ppu->MemoryData(), inst.ppu->MemorySize());
    }
    return static_cast<int>(res.handle);
}

WASM_EXPORT int rpcs3_wasm_unload_prx(uint32_t handle) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.prx) return -1;
    const bool ok = inst.prx->UnloadModule(handle, inst.ppu->MemoryData(), inst.ppu->MemorySize());
    if (ok && inst.ppu_jit) {
        inst.ppu_jit->Clear();
    }
    return ok ? 0 : -1;
}

WASM_EXPORT uint32_t rpcs3_wasm_prx_get_loaded_count() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.prx) return 0;
    return static_cast<uint32_t>(inst.prx->LoadedModuleCount());
}

WASM_EXPORT uint32_t rpcs3_wasm_hle_get_unresolved_count() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.hle) return 0;
    return static_cast<uint32_t>(inst.hle->UnresolvedLog().size());
}

WASM_EXPORT uint32_t rpcs3_wasm_hle_get_registered_count() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.hle) return 0;
    return static_cast<uint32_t>(inst.hle->RegisteredCount());
}

WASM_EXPORT uint32_t rpcs3_wasm_hle_register_stub(const char* module_name, uint32_t nid) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.hle || !inst.ppu || !module_name) return 0;
    return inst.hle->RegisterStub(module_name, nid, inst.ppu->MemoryData(), inst.ppu->MemorySize());
}

WASM_EXPORT uint32_t rpcs3_wasm_scheduler_context_switches() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.lv2) return 0;
    return static_cast<uint32_t>(inst.lv2->Scheduler().ContextSwitchCount());
}

WASM_EXPORT const char* rpcs3_wasm_get_last_error() {
    return GetInstance().last_error.c_str();
}

WASM_EXPORT const char* rpcs3_wasm_get_tty() {
    return GetInstance().last_tty.c_str();
}

WASM_EXPORT void rpcs3_wasm_clear_tty() {
    GetInstance().last_tty.clear();
}

WASM_EXPORT void rpcs3_wasm_set_audio_sample_rate(uint32_t sample_rate) {
    auto& inst = GetInstance();
    if (inst.initialized && inst.audio) {
        inst.audio->SetOutputSampleRate(sample_rate);
    }
}

WASM_EXPORT uint32_t rpcs3_wasm_pull_audio(float* out_stereo, uint32_t frames) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.audio) return 0;
    return inst.audio->PullFrames(out_stereo, frames);
}

WASM_EXPORT uint32_t rpcs3_wasm_push_test_tone(float freq_hz, uint32_t frames) {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.audio) return 0;
    return inst.audio->PushTestTone(freq_hz, frames, 0.25f);
}

WASM_EXPORT uint32_t rpcs3_wasm_get_audio_available() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.audio) return 0;
    return inst.audio->AvailableFrames();
}

WASM_EXPORT uint64_t rpcs3_wasm_get_audio_underruns() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.audio) return 0;
    return inst.audio->Underruns();
}

WASM_EXPORT uint64_t rpcs3_wasm_get_audio_overruns() {
    auto& inst = GetInstance();
    if (!inst.initialized || !inst.audio) return 0;
    return inst.audio->Overruns();
}

WASM_EXPORT int rpcs3_wasm_mount_vfs_file(const char* path, const uint8_t* data, uint32_t size) {
    auto& inst = GetInstance();
    if (!inst.initialized || !path) return -1;
    std::vector<uint8_t> buf;
    if (data && size > 0) {
        buf.assign(data, data + size);
    }
    inst.lv2->MountFile(std::string(path), buf);
    return 0;
}

WASM_EXPORT void rpcs3_wasm_rsx_submit_cmd(uint32_t method, uint32_t arg) {
    auto& inst = GetInstance();
    if (!inst.initialized) return;
    inst.rsx->Commands().ProcessMethod(method, arg);
}

WASM_EXPORT uint64_t rpcs3_wasm_rsx_get_draws_issued() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return inst.rsx->Commands().DrawsIssued();
}

WASM_EXPORT uint32_t rpcs3_wasm_rsx_get_unhandled_count() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return static_cast<uint32_t>(inst.rsx->Commands().UnhandledMethods().size());
}

WASM_EXPORT uint32_t rpcs3_wasm_rsx_get_recorded_draw_count() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return static_cast<uint32_t>(inst.rsx->RecordedDraws().size());
}

WASM_EXPORT int rpcs3_wasm_rsx_get_recorded_draw(uint32_t idx, uint32_t* out_u32) {
    auto& inst = GetInstance();
    if (!inst.initialized || !out_u32) return -1;
    const auto& draws = inst.rsx->RecordedDraws();
    if (idx >= draws.size()) return -1;
    const auto& d = draws[idx];
    out_u32[0] = static_cast<uint32_t>(d.primitive);
    out_u32[1] = d.first;
    out_u32[2] = d.count;
    out_u32[3] = d.indexed ? 1u : 0u;
    out_u32[4] = d.viewport.x;
    out_u32[5] = d.viewport.y;
    out_u32[6] = d.viewport.width;
    out_u32[7] = d.viewport.height;
    out_u32[8] = (d.depth_test ? 1u : 0u) | (d.depth_write ? 2u : 0u) |
                 (d.stencil_test ? 4u : 0u) | (d.blend_enable ? 8u : 0u);
    out_u32[9] = d.index_offset;
    return 0;
}

WASM_EXPORT void rpcs3_wasm_rsx_clear_recorded_draws() {
    auto& inst = GetInstance();
    if (!inst.initialized) return;
    inst.rsx->ClearRecordedDraws();
}

WASM_EXPORT void rpcs3_wasm_rsx_get_clear_color(float* out_rgba) {
    auto& inst = GetInstance();
    if (!inst.initialized || !out_rgba) return;
    const auto& cs = inst.rsx->Commands().ClearState();
    out_rgba[0] = cs.color[0];
    out_rgba[1] = cs.color[1];
    out_rgba[2] = cs.color[2];
    out_rgba[3] = cs.color[3];
}

WASM_EXPORT uint64_t rpcs3_wasm_ppu_get_executed() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return inst.ppu->State().executed_instructions;
}

WASM_EXPORT uint64_t rpcs3_wasm_spu_get_executed() {
    auto& inst = GetInstance();
    if (!inst.initialized) return 0;
    return inst.spu->State().executed_instructions;
}

WASM_EXPORT const char* rpcs3_wasm_get_upstream_commit() {
    return "127867be7ace3eb40b2bdc0ac0b2e75bfedce18b";
}

WASM_EXPORT const char* rpcs3_wasm_get_version() {
    return "2.00.0-wasm";
}
