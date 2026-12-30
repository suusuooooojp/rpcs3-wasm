#include "loader/prx_loader.h"
#include "cpu/ppu_interpreter.h"
#include "loader/elf_loader.h"
#include "platform/platform_runtime.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace rpcs3_wasm {

namespace {
constexpr uint8_t  ELFCLASS64  = 2u;
constexpr uint8_t  ELFDATA2MSB = 2u;
constexpr uint16_t EM_PPC64    = 21u;
constexpr uint16_t ET_REL      = 1u;
constexpr uint16_t ET_DYN      = 3u;
constexpr uint16_t ET_SCE_PPURELOCATABLEEXEC = 0xFFA4u;

constexpr uint32_t PT_LOAD     = 1u;
constexpr uint32_t SHT_RELA    = 4u;
constexpr uint32_t SHT_SYMTAB  = 2u;

// Standard PowerPC64 ELF relocation types (matches RPCS3 Loader/ELF.h)
constexpr uint32_t R_PPC64_NONE            = 0u;
constexpr uint32_t R_PPC64_ADDR32          = 1u;
constexpr uint32_t R_PPC64_ADDR16_LO       = 4u;
constexpr uint32_t R_PPC64_ADDR16_HI       = 5u;
constexpr uint32_t R_PPC64_ADDR16_HA       = 6u;
constexpr uint32_t R_PPC64_REL24           = 10u;
constexpr uint32_t R_PPC64_RELATIVE        = 22u;
constexpr uint32_t R_PPC64_REL32           = 26u;
constexpr uint32_t R_PPC64_ADDR64          = 38u;
constexpr uint32_t R_PPC64_ADDR16_HIGHER   = 39u;
constexpr uint32_t R_PPC64_ADDR16_HIGHERA  = 40u;
constexpr uint32_t R_PPC64_ADDR16_HIGHEST  = 41u;
constexpr uint32_t R_PPC64_ADDR16_HIGHESTA = 42u;
constexpr uint32_t R_PPC64_REL64           = 44u;

std::string read_strtab(const uint8_t* strtab, size_t strtab_size, uint32_t off) {
    if (!strtab || off >= strtab_size) return {};
    std::string out;
    for (size_t i = off; i < strtab_size && out.size() < 256; ++i) {
        if (strtab[i] == 0) break;
        out.push_back(static_cast<char>(strtab[i]));
    }
    return out;
}
} // namespace

std::string HleModuleRegistry::MakeKey(const std::string& mod, uint32_t nid) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), ":%08X", nid);
    return mod + buf;
}

void HleModuleRegistry::RegisterFunction(const std::string& module_name, uint32_t nid,
                                         const std::string& symbol_name, HleFn fn) {
    entries_[MakeKey(module_name, nid)] = Entry{symbol_name, std::move(fn)};
    if (!symbol_name.empty()) {
        sym_to_mod_nid_[symbol_name] = {module_name, nid};
    }
}

bool HleModuleRegistry::HasFunction(const std::string& module_name, uint32_t nid) const {
    return entries_.find(MakeKey(module_name, nid)) != entries_.end();
}

bool HleModuleRegistry::FindBySymbolName(const std::string& symbol_name,
                                         std::string& out_module, uint32_t& out_nid) const {
    auto it = sym_to_mod_nid_.find(symbol_name);
    if (it == sym_to_mod_nid_.end()) return false;
    out_module = it->second.first;
    out_nid = it->second.second;
    return true;
}

uint32_t HleModuleRegistry::RegisterStub(const std::string& module_name, uint32_t nid,
                                         uint8_t* mem, uint32_t mem_size) {
    const std::string key = MakeKey(module_name, nid);
    auto existing = stub_addrs_by_key_.find(key);
    if (existing != stub_addrs_by_key_.end()) {
        return existing->second;
    }
    if (!mem || next_stub_addr_ + kHleStubSize > kHleStubLimit ||
        next_stub_addr_ + kHleStubSize > mem_size) {
        return 0;
    }
    const uint32_t addr = next_stub_addr_;
    next_stub_addr_ += kHleStubSize;
    // Standard PPC64 HLE trampoline: [sc; blr] — caller uses `bl stub` with r3..r6,
    // no r11 = 0xFFFF0000 sentinel required.
    write_be32(mem + addr, 0x44000002u);      // sc
    write_be32(mem + addr + 4u, 0x4E800020u); // blr
    stubs_by_addr_[addr] = HleStubEntry{module_name, nid, addr};
    stub_addrs_by_key_[key] = addr;
    return addr;
}

const HleStubEntry* HleModuleRegistry::FindStubByAddr(uint32_t addr) const {
    auto it = stubs_by_addr_.find(addr);
    return it != stubs_by_addr_.end() ? &it->second : nullptr;
}

void HleModuleRegistry::ReemitStubs(uint8_t* mem, uint32_t mem_size) const {
    if (!mem) return;
    for (const auto& [addr, _] : stubs_by_addr_) {
        if (addr + kHleStubSize <= mem_size) {
            write_be32(mem + addr, 0x44000002u);      // sc
            write_be32(mem + addr + 4u, 0x4E800020u); // blr
        }
    }
}

int64_t HleModuleRegistry::Invoke(const std::string& module_name, uint32_t nid,
                                  uint64_t r3, uint64_t r4, uint64_t r5, uint64_t r6,
                                  bool& resolved) {
    const std::string key = MakeKey(module_name, nid);
    auto it = entries_.find(key);
    if (it == entries_.end() || !it->second.fn) {
        resolved = false;
        if (std::find(unresolved_log_.begin(), unresolved_log_.end(), key) == unresolved_log_.end()) {
            unresolved_log_.push_back(key);
        }
        return static_cast<int64_t>(0x80010003LL); // CELL_ENOSYS
    }
    resolved = true;
    return it->second.fn(r3, r4, r5, r6);
}

std::string HleModuleRegistry::FindSymbolName(const std::string& module_name, uint32_t nid) const {
    auto it = entries_.find(MakeKey(module_name, nid));
    return (it == entries_.end()) ? std::string{} : it->second.name;
}

void HleModuleRegistry::RegisterCoreModules() {
    // cellSysmodule (stateful load/unload/isLoaded tracking)
    RegisterFunction("cellSysmodule", 0x63FF6FF9u, "cellSysmoduleInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSysmodule", 0x32267A31u, "cellSysmoduleLoadModule",
                     [this](uint64_t id, uint64_t, uint64_t, uint64_t) -> int64_t {
                         loaded_sysmodules_[static_cast<uint32_t>(id)] = true;
                         return 0;
                     });
    RegisterFunction("cellSysmodule", 0x112A5EE9u, "cellSysmoduleUnloadModule",
                     [this](uint64_t id, uint64_t, uint64_t, uint64_t) -> int64_t {
                         loaded_sysmodules_.erase(static_cast<uint32_t>(id));
                         return 0;
                     });
    RegisterFunction("cellSysmodule", 0x5A59E258u, "cellSysmoduleIsLoaded",
                     [this](uint64_t id, uint64_t, uint64_t, uint64_t) -> int64_t {
                         auto it = loaded_sysmodules_.find(static_cast<uint32_t>(id));
                         return (it != loaded_sysmodules_.end() && it->second) ? 0 : static_cast<int64_t>(0x80012001LL);
                     });

    // cellSysutil
    RegisterFunction("cellSysutil", 0x189A74DAu, "cellSysutilCheckCallback",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSysutil", 0x40E895D3u, "cellSysutilGetSystemParamInt",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSysutil", 0x938013A0u, "cellSysutilGetSystemParamString",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // sysPrxForUser
    RegisterFunction("sysPrxForUser", 0xE6F2C1E7u, "sys_process_exit",
                     [](uint64_t code, uint64_t, uint64_t, uint64_t) -> int64_t { return static_cast<int64_t>(code); });
    RegisterFunction("sysPrxForUser", 0x350D454Eu, "sys_ppu_thread_get_id",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("sysPrxForUser", 0x2F85C0EFu, "sys_lwmutex_create",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellGcmSys (stateful flip & mode tracking)
    RegisterFunction("cellGcmSys", 0x21AC3697u, "cellGcmGetControlRegister",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0x4AE8D215u, "cellGcmSetFlipMode",
                     [this](uint64_t mode, uint64_t, uint64_t, uint64_t) -> int64_t {
                         gcm_flip_mode_ = static_cast<uint32_t>(mode);
                         return 0;
                     });
    RegisterFunction("cellGcmSys", 0x99D397ACu, "cellGcmGetCurrentField",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0x72A577CEu, "cellGcmGetFlipStatus",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return gcm_flip_pending_ ? 1 : 0;
                     });
    RegisterFunction("cellGcmSys", 0xB2E761D4u, "cellGcmResetFlipStatus",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         gcm_flip_pending_ = false;
                         HleGcmFifoState::FlipEntry fe;
                         while (gcm_fifo_.CompleteNextFlip(fe)) {}
                         return 0;
                     });

    // cellAudio (stateful init & port lifecycle)
    RegisterFunction("cellAudio", 0x0B168F92u, "cellAudioInit",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (audio_initialized_) return static_cast<int64_t>(0x80310701LL); // ALREADY_INIT
                         audio_initialized_ = true;
                         return 0;
                     });
    RegisterFunction("cellAudio", 0xCA5AC370u, "cellAudioQuit",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!audio_initialized_) return static_cast<int64_t>(0x80310703LL); // NOT_INIT
                         audio_initialized_ = false;
                         audio_ports_open_.clear();
                         audio_ports_running_.clear();
                         return 0;
                     });
    RegisterFunction("cellAudio", 0x89BE28F2u, "cellAudioPortStart",
                     [this](uint64_t port, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!audio_initialized_) return static_cast<int64_t>(0x80310703LL);
                         audio_ports_running_[static_cast<uint32_t>(port)] = true;
                         return 0;
                     });
    RegisterFunction("cellAudio", 0x5B1E2C73u, "cellAudioPortStop",
                     [this](uint64_t port, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!audio_initialized_) return static_cast<int64_t>(0x80310703LL);
                         audio_ports_running_[static_cast<uint32_t>(port)] = false;
                         return 0;
                     });

    // cellPad (stateful init lifecycle)
    RegisterFunction("cellPad", 0x1CF98800u, "cellPadInit",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (pad_initialized_) return static_cast<int64_t>(0x80121103LL); // ALREADY_INITIALIZED
                         pad_initialized_ = true;
                         return 0;
                     });
    RegisterFunction("cellPad", 0x4D9B75D5u, "cellPadEnd",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!pad_initialized_) return static_cast<int64_t>(0x80121102LL); // NOT_INITIALIZED
                         pad_initialized_ = false;
                         return 0;
                     });
    RegisterFunction("cellPad", 0xA703A51Du, "cellPadGetInfo2",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return pad_initialized_ ? 0 : static_cast<int64_t>(0x80121102LL);
                     });

    // cellFs
    RegisterFunction("cellFs", 0x718BF5F8u, "cellFsOpen",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x4D5FF8E2u, "cellFsRead",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xECD513B5u, "cellFsWrite",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x2CB51F0Du, "cellFsClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x7DE6DCEDu, "cellFsStat",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellResc
    RegisterFunction("cellResc", 0x28562605u, "cellRescInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellResc", 0xB80982A5u, "cellRescExit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellGame
    RegisterFunction("cellGame", 0xF52639EAu, "cellGameBootCheck",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGame", 0x70ACEC67u, "cellGameContentPermit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Extended PSL1GHT / SDK NIDs
    RegisterFunction("cellGcmSys", 0xE315A0B2u, "cellGcmGetConfiguration",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0x21397818u, "cellGcmAddressToOffset",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0x15BAE46Bu, "cellGcmGetTiledPitchSize",
                     [](uint64_t size, uint64_t, uint64_t, uint64_t) -> int64_t { return static_cast<int64_t>((size + 0xFFu) & ~0xFFu); });
    RegisterFunction("cellGcmSys", 0xDC09357Eu, "cellGcmSetFlip",
                     [this](uint64_t buf_id, uint64_t, uint64_t, uint64_t) -> int64_t {
                         gcm_flip_pending_ = true;
                         gcm_fifo_.QueueFlip(static_cast<uint32_t>(buf_id), gcm_flip_mode_);
                         return 0;
                     });

    RegisterFunction("cellAudio", 0xCD7BC431u, "cellAudioPortOpen",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!audio_initialized_) return static_cast<int64_t>(0x80310703LL);
                         const uint32_t port = next_audio_port_++;
                         audio_ports_open_[port] = true;
                         audio_ports_running_[port] = false;
                         return static_cast<int64_t>(port);
                     });
    RegisterFunction("cellAudio", 0x4129FE2Du, "cellAudioPortClose",
                     [this](uint64_t port, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!audio_initialized_) return static_cast<int64_t>(0x80310703LL);
                         audio_ports_open_.erase(static_cast<uint32_t>(port));
                         audio_ports_running_.erase(static_cast<uint32_t>(port));
                         return 0;
                     });
    RegisterFunction("cellAudio", 0x74A66AF0u, "cellAudioGetPortConfig",
                     [this](uint64_t port, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!audio_initialized_) return static_cast<int64_t>(0x80310703LL);
                         return audio_ports_open_.count(static_cast<uint32_t>(port)) ? 0 : static_cast<int64_t>(0x80310705LL);
                     });

    RegisterFunction("cellPad", 0x8B72CDA1u, "cellPadGetData",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return pad_initialized_ ? 0 : static_cast<int64_t>(0x80121102LL);
                     });

    RegisterFunction("cellSysutil", 0x9D98AFA0u, "cellSysutilRegisterCallback",
                     [this](uint64_t slot, uint64_t fn, uint64_t, uint64_t) -> int64_t {
                         if (slot >= 4u) return static_cast<int64_t>(0x8002B101LL);
                         sysutil_callbacks_[static_cast<uint32_t>(slot)] = fn;
                         return 0;
                     });
    RegisterFunction("cellSysutil", 0x02FF3C1Bu, "cellSysutilUnregisterCallback",
                     [this](uint64_t slot, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (slot >= 4u) return static_cast<int64_t>(0x8002B101LL);
                         sysutil_callbacks_.erase(static_cast<uint32_t>(slot));
                         return 0;
                     });

    // cellPngDec
    RegisterFunction("cellPngDec", 0x157D30C5u, "cellPngDecCreate",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0x820DAE1Au, "cellPngDecDestroy",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0xD2BC5BFD, "cellPngDecOpen",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0x9CCDCC95u, "cellPngDecReadHeader",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0xE97C9BD4u, "cellPngDecSetParameter",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0x2310F155u, "cellPngDecDecodeData",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0x5B3D1FF1u, "cellPngDecClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellJpgDec
    RegisterFunction("cellJpgDec", 0xA7978F59u, "cellJpgDecCreate",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellJpgDec", 0xD8EA91F8u, "cellJpgDecDestroy",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellJpgDec", 0x976CA5C2u, "cellJpgDecOpen",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellJpgDec", 0x6D9EBCCFu, "cellJpgDecReadHeader",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellJpgDec", 0xE08F3910u, "cellJpgDecSetParameter",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellJpgDec", 0xAF8BB012u, "cellJpgDecDecodeData",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellFont
    RegisterFunction("cellFont", 0x7A0A83C4u, "cellFontInitLibrary",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFont", 0xFF0A39A1u, "cellFontEndLibrary",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFont", 0xA83D6D90u, "cellFontOpenFontset",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFont", 0x2F05B451u, "cellFontSetScalePixel",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFont", 0xF0252C0Bu, "cellFontRenderCharGlyphImage",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFont", 0x26D0E860u, "cellFontCloseFont",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGame", 0xDB9819F3u, "cellGameDataCheck",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGame", 0x3A5D726Au, "cellGameGetParamString",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGame", 0xB7A45CAFu, "cellGameGetParamInt",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellNetCtl (stateful init lifecycle)
    RegisterFunction("cellNetCtl", 0xBD5A59FCu, "cellNetCtlInit",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (netctl_initialized_) return static_cast<int64_t>(0x80130102LL);
                         netctl_initialized_ = true;
                         return 0;
                     });
    RegisterFunction("cellNetCtl", 0x105EE2CBu, "cellNetCtlTerm",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!netctl_initialized_) return static_cast<int64_t>(0x80130101LL);
                         netctl_initialized_ = false;
                         return 0;
                     });
    RegisterFunction("cellNetCtl", 0x8B3EBA69u, "cellNetCtlGetState",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return netctl_initialized_ ? 0 : static_cast<int64_t>(0x80130101LL);
                     });

    // cellUserInfo
    RegisterFunction("cellUserInfo", 0x2F05B453u, "cellUserInfoGetStat",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellSaveData
    RegisterFunction("cellSaveData", 0x2708B9FAu, "cellSaveDataListLoad2",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSaveData", 0x2A8EADA2u, "cellSaveDataListSave2",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellSpurs (stateful init/finalize lifecycle)
    auto spurs_initialized = std::make_shared<bool>(false);
    RegisterFunction("cellSpurs", 0xACFC8DBCu, "cellSpursInitialize",
                     [this, spurs_initialized](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (*spurs_initialized) return static_cast<int64_t>(0x80410703LL); // CELL_SPURS_CORE_ERROR_BUSY
                         *spurs_initialized = true;
                         spurs_sched_.Reset();
                         return 0;
                     });
    RegisterFunction("cellSpurs", 0xCA4C4600u, "cellSpursFinalize",
                     [this, spurs_initialized](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (!*spurs_initialized) return static_cast<int64_t>(0x80410702LL); // CELL_SPURS_CORE_ERROR_STAT
                         *spurs_initialized = false;
                         spurs_sched_.Reset();
                         return 0;
                     });
    RegisterFunction("cellSpurs", 0xAA6269A8u, "cellSpursAttributeInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x82275C1Cu, "cellSpursCreateTaskset",
                     [this, spurs_initialized](uint64_t, uint64_t, uint64_t prio, uint64_t) -> int64_t {
                         if (!*spurs_initialized) return static_cast<int64_t>(0x80410702LL);
                         spurs_sched_.AddWorkload("taskset", static_cast<uint8_t>(prio & 0xFu));
                         return 0;
                     });
    RegisterFunction("cellSpurs", 0x9F72ADD3u, "cellSpursShutdownTaskset",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellSync
    RegisterFunction("cellSync", 0xA9072DEEu, "cellSyncMutexInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x1BB675C2u, "cellSyncMutexLock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x91F2B7B0u, "cellSyncMutexUnlock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x07254FDAu, "cellSyncBarrierInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Extended cellFs
    RegisterFunction("cellFs", 0xA397D042u, "cellFsLseek",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xEF3EFA34u, "cellFsFstat",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x7F4677A8u, "cellFsUnlink",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xBA901FE6u, "cellFsMkdir",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // sysPrxForUser lightweight mutex helpers
    RegisterFunction("sysPrxForUser", 0x2F85C0EFu, "sys_lwmutex_create",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("sysPrxForUser", 0xC3476D0Cu, "sys_lwmutex_destroy",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("sysPrxForUser", 0x1573DC3Fu, "sys_lwmutex_lock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("sysPrxForUser", 0x1BC200F4u, "sys_lwmutex_unlock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellMsgDialog (stateful open/close)
    auto msg_dialog_open = std::make_shared<bool>(false);
    RegisterFunction("cellMsgDialog", 0x3E22CB4Bu, "cellMsgDialogOpen2",
                     [msg_dialog_open](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (*msg_dialog_open) return static_cast<int64_t>(0x8002B301LL); // BUSY
                         *msg_dialog_open = true;
                         return 0;
                     });
    RegisterFunction("cellMsgDialog", 0x62B0F803u, "cellMsgDialogClose",
                     [msg_dialog_open](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         *msg_dialog_open = false;
                         return 0;
                     });
    RegisterFunction("cellMsgDialog", 0x4C041A90u, "cellMsgDialogAbort",
                     [msg_dialog_open](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         *msg_dialog_open = false;
                         return 0;
                     });

    // cellOskDialog
    RegisterFunction("cellOskDialog", 0x76D455C8u, "cellOskDialogLoadAsync",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellOskDialog", 0x3D8A4D2Au, "cellOskDialogUnloadAsync",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellSysCache
    RegisterFunction("cellSysCache", 0x1E7B1C9Cu, "cellSysCacheMount",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSysCache", 0x74F2B3F1u, "cellSysCacheClear",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Extended cellGcmSys
    RegisterFunction("cellGcmSys", 0xE315A0B2u, "cellGcmGetConfiguration",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0xA47C09FFu, "cellGcmSetDisplayBuffer",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0x99D397EAu, "cellGcmFlush",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellVdec
    RegisterFunction("cellVdec", 0xB6BBCD5Du, "cellVdecOpen",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellVdec", 0x16698E83u, "cellVdecClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellVdec", 0xC757C2AAu, "cellVdecStartSeq",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellVdec", 0x824433F0u, "cellVdecEndSeq",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellAdec
    RegisterFunction("cellAdec", 0xD00A6988u, "cellAdecOpen",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellAdec", 0x847D2380u, "cellAdecClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellAdec", 0x7E4A4A49u, "cellAdecStartSeq",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellAdec", 0xE2EA549Bu, "cellAdecEndSeq",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellRudp
    RegisterFunction("cellRudp", 0x7C2F751Bu, "cellRudpInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellRudp", 0x3A2067C6u, "cellRudpEnd",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellRudp", 0x7410F703u, "cellRudpCreateContext",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellHttp
    RegisterFunction("cellHttp", 0xE7102E38u, "cellHttpInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellHttp", 0xC8F79415u, "cellHttpEnd",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellHttp", 0x3B020069u, "cellHttpCreateClient",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellSsl
    RegisterFunction("cellSsl", 0xFB02C9D2u, "cellSslInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSsl", 0x1650AEA4u, "cellSslEnd",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSsl", 0x7B665A79u, "cellSslCertificateLoader",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Extended cellAudio / cellPad / cellSaveData / cellPngDec / cellJpgDec
    RegisterFunction("cellAudio", 0x377E0CD9u, "cellAudioAddData",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellAudio", 0x04AF134Eu, "cellAudioCreateNotifyEventQueue",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPad", 0x578E3C98u, "cellPadSetPortSetting",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPad", 0xF65544EEu, "cellPadSetActDirect",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSaveData", 0x8B7ED64Bu, "cellSaveDataAutoLoad2",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSaveData", 0x4DD03A4Eu, "cellSaveDataAutoSave2",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPngDec", 0x48436B2Du, "cellPngDecClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellJpgDec", 0x2F3B1201u, "cellJpgDecClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellCamera
    RegisterFunction("cellCamera", 0xBF47C5DDu, "cellCameraInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellCamera", 0x379C5DD6u, "cellCameraEnd",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellCamera", 0x7A4B038Bu, "cellCameraOpenEx",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellCamera", 0x217F51A5u, "cellCameraClose",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellGem (PS Move)
    RegisterFunction("cellGem", 0x7B594B0Au, "cellGemInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGem", 0xA8C8941Du, "cellGemEnd",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGem", 0x8F8C3A4Bu, "cellGemGetState",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellTrophy / sceNpTrophy
    auto trophy_init = std::make_shared<bool>(false);
    RegisterFunction("sceNpTrophy", 0x370136FEu, "sceNpTrophyInit",
                     [trophy_init](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         *trophy_init = true;
                         return 0;
                     });
    RegisterFunction("sceNpTrophy", 0xA7911A9Au, "sceNpTrophyTerm",
                     [trophy_init](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         *trophy_init = false;
                         return 0;
                     });
    RegisterFunction("sceNpTrophy", 0x8CEEDD21u, "sceNpTrophyUnlockTrophy",
                     [trophy_init](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return *trophy_init ? 0 : static_cast<int64_t>(0x80022901LL);
                     });
    RegisterFunction("sceNpTrophy", 0x079F0E8Bu, "sceNpTrophyGetTrophyUnlockState",
                     [trophy_init](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return *trophy_init ? 0 : static_cast<int64_t>(0x80022901LL);
                     });

    // cellL10n
    RegisterFunction("cellL10n", 0x0F6E7B01u, "UTF8toUCS2",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellL10n", 0x71E64042u, "UCS2toUTF8",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellL10n", 0xB8F0B490u, "UTF8toSJIS",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellMusic
    RegisterFunction("cellMusic", 0x7A9C3F10u, "cellMusicInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellMusic", 0x3B5E1A22u, "cellMusicFinalize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellMusic", 0x9C4F8E33u, "cellMusicGetPlaybackStatus",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Extended cellGcmSys (stateful tile/zcull/label tables matching RSX slot limits)
    auto gcm_tiles = std::make_shared<std::array<bool, 15>>();
    gcm_tiles->fill(false);
    auto gcm_zcull = std::make_shared<std::array<bool, 8>>();
    gcm_zcull->fill(false);
    RegisterFunction("cellGcmSys", 0x4524CCCDu, "cellGcmSetTileInfo",
                     [gcm_tiles](uint64_t idx, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (idx >= gcm_tiles->size()) return static_cast<int64_t>(0x802100FFLL);
                         (*gcm_tiles)[idx] = true;
                         return 0;
                     });
    RegisterFunction("cellGcmSys", 0xBD100DBCu, "cellGcmBindTile",
                     [gcm_tiles](uint64_t idx, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (idx >= gcm_tiles->size()) return static_cast<int64_t>(0x802100FFLL);
                         return (*gcm_tiles)[idx] ? 0 : static_cast<int64_t>(0x802100FFLL);
                     });
    RegisterFunction("cellGcmSys", 0xD34A420Du, "cellGcmBindZcull",
                     [gcm_zcull](uint64_t idx, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (idx >= gcm_zcull->size()) return static_cast<int64_t>(0x802100FFLL);
                         (*gcm_zcull)[idx] = true;
                         return 0;
                     });
    RegisterFunction("cellGcmSys", 0xF80196C1u, "cellGcmGetLabelAddress",
                     [](uint64_t idx, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (idx >= 256u) return 0;
                         return static_cast<int64_t>(0x40000000ULL + idx * 16ULL);
                     });
    RegisterFunction("cellGcmSys", 0x21AC3697u, "cellGcmAddressToOffset",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Extended cellSpurs & cellFs & cellAudio & cellPad
    RegisterFunction("cellSpurs", 0xC56defb5u, "cellSpursGetWorkloadFlag",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x373523D4u, "cellSpursEventFlagInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x9B882495u, "cellFsOpendir",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x5C74903Du, "cellFsReaddir",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xFF42DCC3u, "cellFsClosedir",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xF12EECC8u, "cellFsRename",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x2796FDF3u, "cellFsRmdir",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellAudio", 0x4109D08Cu, "cellAudioGetPortTimestamp",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellAudio", 0xE40E99C7u, "cellAudioSetPersonalDevice",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellPad", 0x6BC09C61u, "cellPadGetRawData",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Additional cellGcmSys tile/zcull/io/vblank control APIs
    RegisterFunction("cellGcmSys", 0xD9B7653Eu, "cellGcmUnbindTile",
                     [gcm_tiles](uint64_t idx, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (idx >= gcm_tiles->size()) return static_cast<int64_t>(0x802100FFLL);
                         (*gcm_tiles)[idx] = false;
                         return 0;
                     });
    RegisterFunction("cellGcmSys", 0xA75640E8u, "cellGcmUnbindZcull",
                     [gcm_zcull](uint64_t idx, uint64_t, uint64_t, uint64_t) -> int64_t {
                         if (idx >= gcm_zcull->size()) return static_cast<int64_t>(0x802100FFLL);
                         (*gcm_zcull)[idx] = false;
                         return 0;
                     });
    RegisterFunction("cellGcmSys", 0xA41EF7E8u, "cellGcmSetFlipImmediate",
                     [this](uint64_t buf_id, uint64_t, uint64_t, uint64_t) -> int64_t {
                         gcm_flip_pending_ = true;
                         gcm_fifo_.QueueFlip(static_cast<uint32_t>(buf_id));
                         return 0;
                     });
    RegisterFunction("cellGcmSys", 0xA547ADDEu, "cellGcmMapMainMemory",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0xD0B1D189u, "cellGcmSetDefaultCommandBuffer",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0xA53D12AEu, "cellGcmSetDisplayBuffer",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellGcmSys", 0x9BA451E4u, "cellGcmSetDefaultFifoSize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // Additional cellSpurs & cellSync APIs
    RegisterFunction("cellSpurs", 0xAA6269A8u, "cellSpursAttributeInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x1D46FEDFu, "cellSpursInitializeWithAttribute",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x39C173FBu, "cellSpursGetNumSpuThread",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x80A29E27u, "cellSpursSetPriorities",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0xA789E631u, "cellSpursEventFlagWait",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0xF5507729u, "cellSpursEventFlagSet",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x4AC7BAE4u, "cellSpursEventFlagClear",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x84D2F6D5u, "cellSpursBarrierInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0xA839A4D9u, "cellSpursCreateTask",
                     [this](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t {
                         return static_cast<int64_t>(spurs_sched_.AddWorkload("spurs_task", 8u));
                     });
    RegisterFunction("cellSpurs", 0x738E40E6u, "cellSpursJoinTaskset",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSpurs", 0x9F72ADD3u, "cellSpursJoinWorkload",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0xA9072DEEu, "cellSyncMutexInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x1BB675C2u, "cellSyncMutexLock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0xD06918C4u, "cellSyncMutexTryLock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x91F2B7B0u, "cellSyncMutexUnlock",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x07254FDBu, "cellSyncBarrierInitialize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x35F21355u, "cellSyncBarrierNotify",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellSync", 0x6C272124u, "cellSyncBarrierWait",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });

    // cellResc resolution scaler & cellFs extra APIs
    RegisterFunction("cellResc", 0x518EE6A6u, "cellRescInit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellResc", 0x2EA94661u, "cellRescExit",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellResc", 0xE8F3E64Bu, "cellRescSetDisplayMode",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellResc", 0x10DB6204u, "cellRescSetBufferAddress",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellResc", 0x6D9C761Au, "cellRescSetConvertAndFlip",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x171F4F76u, "cellFsSetIoBufferFromDefaultContainer",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xA895DFD6u, "cellFsTruncate",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0xB1840B53u, "cellFsGetFreeSize",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
    RegisterFunction("cellFs", 0x9C096E6Du, "cellFsFsync",
                     [](uint64_t, uint64_t, uint64_t, uint64_t) -> int64_t { return 0; });
}

void HleModuleRegistry::Clear() {
    entries_.clear();
    sym_to_mod_nid_.clear();
    stubs_by_addr_.clear();
    stub_addrs_by_key_.clear();
    next_stub_addr_ = kHleStubBase;
    loaded_sysmodules_.clear();
    audio_ports_open_.clear();
    audio_ports_running_.clear();
    sysutil_callbacks_.clear();
    gcm_flip_pending_ = false;
    gcm_flip_mode_ = 0;
    audio_initialized_ = false;
    next_audio_port_ = 0;
    pad_initialized_ = false;
    netctl_initialized_ = false;
    unresolved_log_.clear();
}

PrxLoadResult PrxLoader::LoadModule(uint8_t* mem, uint32_t mem_size, uint32_t load_base,
                                    const uint8_t* data, size_t size, const std::string& name) {
    PrxLoadResult res;
    if (!mem || !data || size < 4) {
        res.error = "Invalid PRX input buffer or size (< 4 bytes).";
        return res;
    }

    if (Elf64Loader::IsSelfMagic(data, size)) {
        res.is_encrypted_self = true;
        res.error = "Encrypted SPRX/SELF detected (SCE\\0). DRM/decryption bypass is intentionally not implemented.";
        return res;
    }

    if (size < 64) {
        res.error = "Invalid PRX input buffer or size (< 64 bytes).";
        return res;
    }

    if (data[0] != 0x7F || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') {
        res.error = "Invalid PRX ELF magic header.";
        return res;
    }
    if (data[4] != ELFCLASS64 || data[5] != ELFDATA2MSB) {
        res.error = "Unsupported PRX ELF format (expected ELF64 big-endian).";
        return res;
    }

    const uint16_t e_type = read_be16(data + 16);
    if (e_type != ET_SCE_PPURELOCATABLEEXEC && e_type != ET_DYN && e_type != ET_REL) {
        res.error = "Unsupported ELF type for PRX loader (expected ET_SCE_PPURELOCATABLEEXEC / ET_DYN / ET_REL).";
        return res;
    }

    const uint16_t e_machine = read_be16(data + 18);
    if (e_machine != EM_PPC64) {
        res.error = "Unsupported PRX machine architecture (expected EM_PPC64 = 21).";
        return res;
    }

    const uint64_t e_phoff = read_be64(data + 32);
    const uint64_t e_shoff = read_be64(data + 40);
    const uint16_t e_phentsize = read_be16(data + 54);
    const uint16_t e_phnum = read_be16(data + 56);
    const uint16_t e_shentsize = read_be16(data + 58);
    const uint16_t e_shnum = read_be16(data + 60);
    const uint16_t e_shstrndx = read_be16(data + 62);

    PrxModule mod;
    mod.load_base = load_base;
    mod.elf_type = e_type;
    mod.name = name;

    uint32_t max_end = 0;

    // 1. Map PT_LOAD segments at load_base + p_vaddr
    if (e_phnum > 0 && e_phentsize >= 56 && e_phoff + static_cast<uint64_t>(e_phnum) * e_phentsize <= size) {
        for (uint16_t i = 0; i < e_phnum; ++i) {
            const uint8_t* ph = data + e_phoff + static_cast<size_t>(i) * e_phentsize;
            const uint32_t p_type = read_be32(ph + 0);
            if (p_type != PT_LOAD) continue;
            const uint64_t p_offset = read_be64(ph + 8);
            const uint64_t p_vaddr = read_be64(ph + 16);
            const uint64_t p_filesz = read_be64(ph + 32);
            const uint64_t p_memsz = read_be64(ph + 40);

            if (p_offset + p_filesz > size) {
                res.error = "PRX PT_LOAD segment exceeds file size.";
                return res;
            }
            const uint64_t target = static_cast<uint64_t>(load_base) + p_vaddr;
            if (target + p_memsz > mem_size || target + p_memsz < target) {
                res.error = "PRX PT_LOAD segment exceeds guest memory bounds.";
                return res;
            }
            if (p_filesz > 0) {
                std::memcpy(mem + target, data + p_offset, static_cast<size_t>(p_filesz));
            }
            if (p_memsz > p_filesz) {
                std::memset(mem + target + p_filesz, 0, static_cast<size_t>(p_memsz - p_filesz));
            }
            max_end = std::max(max_end, static_cast<uint32_t>(p_vaddr + p_memsz));
        }
    }

    // 2. Parse Section Headers
    const uint8_t* shstrtab = nullptr;
    size_t shstrtab_size = 0;
    const bool has_sections = (e_shnum > 0 && e_shentsize >= 64 &&
                               e_shoff + static_cast<uint64_t>(e_shnum) * e_shentsize <= size);
    if (has_sections) {
        if (e_shstrndx < e_shnum) {
            const uint8_t* sh = data + e_shoff + static_cast<size_t>(e_shstrndx) * e_shentsize;
            const uint64_t off = read_be64(sh + 24);
            const uint64_t sz = read_be64(sh + 32);
            if (off + sz <= size) {
                shstrtab = data + off;
                shstrtab_size = static_cast<size_t>(sz);
            }
        }

        std::vector<std::string> sym_names;
        std::vector<bool> sym_is_undef;

        for (uint16_t i = 0; i < e_shnum; ++i) {
            const uint8_t* sh = data + e_shoff + static_cast<size_t>(i) * e_shentsize;
            PrxSectionInfo sec;
            const uint32_t sh_name = read_be32(sh + 0);
            sec.name = read_strtab(shstrtab, shstrtab_size, sh_name);
            sec.type = read_be32(sh + 4);
            sec.flags = read_be64(sh + 8);
            sec.addr = read_be64(sh + 16);
            sec.offset = read_be64(sh + 24);
            sec.size = read_be64(sh + 32);
            sec.align = read_be64(sh + 48);
            mod.sections.push_back(sec);

            if (e_phnum == 0 && sec.type == 1u /* SHT_PROGBITS */ && (sec.flags & 0x2u /* SHF_ALLOC */) && sec.size > 0) {
                const uint64_t dst = static_cast<uint64_t>(load_base) + sec.addr;
                if (sec.offset + sec.size <= size && dst + sec.size <= mem_size) {
                    std::memcpy(mem + dst, data + sec.offset, static_cast<size_t>(sec.size));
                    const uint64_t end_off = sec.addr + sec.size;
                    if (end_off > mod.mapped_size) mod.mapped_size = static_cast<uint32_t>(end_off);
                }
            }

            if (sec.type == SHT_SYMTAB && sec.offset + sec.size <= size) {
                const uint32_t str_idx = read_be32(sh + 40); // sh_link
                const uint8_t* sym_str = nullptr;
                size_t sym_str_sz = 0;
                if (str_idx < e_shnum) {
                    const uint8_t* ssh = data + e_shoff + static_cast<size_t>(str_idx) * e_shentsize;
                    const uint64_t soff = read_be64(ssh + 24);
                    const uint64_t ssz = read_be64(ssh + 32);
                    if (soff + ssz <= size) {
                        sym_str = data + soff;
                        sym_str_sz = static_cast<size_t>(ssz);
                    }
                }
                for (uint64_t off = 0; off + 24 <= sec.size; off += 24) {
                    const uint8_t* sym = data + sec.offset + off;
                    const uint32_t st_name = read_be32(sym + 0);
                    const uint8_t st_info = sym[4];
                    const uint16_t st_shndx = read_be16(sym + 6);
                    const uint8_t bind = st_info >> 4;
                    const uint64_t st_value = read_be64(sym + 8);
                    const std::string sname = (st_name == 0) ? std::string() : read_strtab(sym_str, sym_str_sz, st_name);
                    sym_names.push_back(sname);
                    sym_is_undef.push_back(st_shndx == 0 && bind != 0 && !sname.empty());
                    if (sname.empty()) continue;
                    if (st_shndx == 0 && bind != 0) {
                        mod.unresolved_symbols.push_back(sname);
                    } else if (bind == 1 || bind == 2) {
                        mod.exported_symbols.push_back(sname);
                        const uint64_t resolved = static_cast<uint64_t>(load_base) + st_value;
                        if (resolved < mem_size) {
                            mod.export_addresses[sname] = static_cast<uint32_t>(resolved);
                            if (sname == "module_start" || sname == "_start") {
                                mod.init_entry = static_cast<uint32_t>(resolved);
                            } else if (sname == "module_stop" || sname == "_fini") {
                                mod.fini_entry = static_cast<uint32_t>(resolved);
                            }
                        }
                    }
                }
            }
        }

        // 3. Apply SHT_RELA relocations against mapped guest memory
        for (const auto& sec : mod.sections) {
            if (sec.type != SHT_RELA || sec.offset + sec.size > size) continue;
            for (uint64_t off = 0; off + 24 <= sec.size; off += 24) {
                const uint8_t* rela = data + sec.offset + off;
                const uint64_t r_offset = read_be64(rela + 0);
                const uint64_t r_info = read_be64(rela + 8);
                const int64_t r_addend = static_cast<int64_t>(read_be64(rela + 16));
                const uint32_t r_type = static_cast<uint32_t>(r_info & 0xFFFFFFFFULL);
                const uint32_t r_sym = static_cast<uint32_t>(r_info >> 32);
                const uint64_t patch_addr = static_cast<uint64_t>(load_base) + r_offset;
                if (patch_addr >= mem_size) continue;

                if (r_sym < sym_is_undef.size() && sym_is_undef[r_sym]) {
                    PrxPendingReloc pr;
                    pr.symbol = sym_names[r_sym];
                    pr.patch_addr = static_cast<uint32_t>(patch_addr);
                    pr.r_type = r_type;
                    pr.r_addend = r_addend;
                    mod.pending_relocs.push_back(std::move(pr));
                    continue;
                }

                switch (r_type) {
                    case R_PPC64_RELATIVE:
                    case R_PPC64_ADDR64: {
                        if (patch_addr + 8 <= mem_size) {
                            const uint64_t val = static_cast<uint64_t>(load_base) + static_cast<uint64_t>(r_addend);
                            write_be64(mem + patch_addr, val);
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR32: {
                        if (patch_addr + 4 <= mem_size) {
                            const uint32_t val = static_cast<uint32_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be32(mem + patch_addr, val);
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_REL32: {
                        if (patch_addr + 4 <= mem_size) {
                            const int64_t val = (static_cast<int64_t>(load_base) + r_addend) - static_cast<int64_t>(patch_addr);
                            write_be32(mem + patch_addr, static_cast<uint32_t>(val));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_LO: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint32_t val = static_cast<uint32_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>(val & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_HI: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint32_t val = static_cast<uint32_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>((val >> 16) & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_HA: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint32_t val = static_cast<uint32_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>(((val + 0x8000u) >> 16) & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_REL24: {
                        if (patch_addr + 4 <= mem_size) {
                            const int64_t target = static_cast<int64_t>(load_base) + r_addend;
                            const int64_t disp = target - static_cast<int64_t>(patch_addr);
                            if ((disp & 3LL) == 0 && disp >= -0x02000000LL && disp <= 0x01FFFFFCLL) {
                                const uint32_t orig = read_be32(mem + patch_addr);
                                const uint32_t patched = (orig & 0xFC000003u) | (static_cast<uint32_t>(disp) & 0x03FFFFFCu);
                                write_be32(mem + patch_addr, patched);
                                mod.relocs.applied++;
                            } else {
                                mod.relocs.unsupported++;
                            }
                        }
                        break;
                    }
                    case R_PPC64_NONE: {
                        mod.relocs.applied++;
                        break;
                    }
                    case R_PPC64_REL64: {
                        if (patch_addr + 8 <= mem_size) {
                            const int64_t val = (static_cast<int64_t>(load_base) + r_addend) - static_cast<int64_t>(patch_addr);
                            write_be64(mem + patch_addr, static_cast<uint64_t>(val));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_HIGHER: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint64_t val = static_cast<uint64_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>((val >> 32) & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_HIGHERA: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint64_t val = static_cast<uint64_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>(((val + 0x8000ull) >> 32) & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_HIGHEST: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint64_t val = static_cast<uint64_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>((val >> 48) & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    case R_PPC64_ADDR16_HIGHESTA: {
                        if (patch_addr + 2 <= mem_size) {
                            const uint64_t val = static_cast<uint64_t>(static_cast<int64_t>(load_base) + r_addend);
                            write_be16(mem + patch_addr, static_cast<uint16_t>(((val + 0x80008000ull) >> 48) & 0xFFFFu));
                            mod.relocs.applied++;
                        }
                        break;
                    }
                    default: {
                        mod.relocs.unsupported++;
                        if (std::find(mod.relocs.unsupported_types.begin(),
                                      mod.relocs.unsupported_types.end(), r_type) == mod.relocs.unsupported_types.end()) {
                            mod.relocs.unsupported_types.push_back(r_type);
                        }
                        break;
                    }
                }
            }
        }
    }

    if (max_end > mod.mapped_size) mod.mapped_size = max_end;
    mod.handle = next_handle_++;
    mod.loaded = true;
    mod.state = PrxModuleState::Loaded;
    modules_[mod.handle] = mod;

    res.success = true;
    res.handle = mod.handle;
    res.module = mod;
    return res;
}

bool PrxLoader::ResolveExport(uint32_t handle, const std::string& symbol_name, uint32_t& out_addr) const {
    auto it = modules_.find(handle);
    if (it == modules_.end()) return false;
    auto eit = it->second.export_addresses.find(symbol_name);
    if (eit == it->second.export_addresses.end()) return false;
    out_addr = eit->second;
    return true;
}

bool PrxLoader::InitializeModule(uint32_t handle) {
    auto it = modules_.find(handle);
    if (it == modules_.end() || it->second.state != PrxModuleState::Loaded) return false;
    it->second.state = PrxModuleState::Initialized;
    return true;
}

bool PrxLoader::FinalizeModule(uint32_t handle) {
    auto it = modules_.find(handle);
    if (it == modules_.end() || it->second.state != PrxModuleState::Initialized) return false;
    it->second.state = PrxModuleState::Finalized;
    return true;
}

bool PrxLoader::ExecuteModuleEntry(PpuInterpreter& ppu, uint32_t handle, uint32_t entry_addr,
                                   uint64_t arg0, uint64_t arg1, uint64_t& out_ret,
                                   std::string& out_error, uint64_t max_insns) {
    out_ret = 0;
    out_error.clear();
    auto it = modules_.find(handle);
    if (it == modules_.end()) {
        out_error = "PRX module handle not found.";
        return false;
    }
    const auto& mod = it->second;
    const uint64_t mod_end = static_cast<uint64_t>(mod.load_base) + mod.mapped_size;
    if ((entry_addr & 3u) != 0 || entry_addr < mod.load_base ||
        static_cast<uint64_t>(entry_addr) + 4u > mod_end || mod_end > ppu.MemorySize()) {
        out_error = "PRX entry point is misaligned or outside mapped module memory.";
        return false;
    }

    constexpr uint32_t kReturnSentinel = 0xFFFFFFF0u;
    auto& st = ppu.State();
    const uint32_t saved_cia = st.cia;
    const uint64_t saved_lr = st.lr;
    const uint64_t saved_r3 = st.gpr[3];
    const uint64_t saved_r4 = st.gpr[4];
    const PpuTrapReason saved_trap = st.trap_reason;
    const int64_t saved_trap_info = st.trap_info;

    st.cia = entry_addr;
    st.lr = kReturnSentinel;
    st.gpr[3] = arg0;
    st.gpr[4] = arg1;
    st.trap_reason = PpuTrapReason::None;
    st.trap_info = 0;

    bool returned_cleanly = false;
    for (uint64_t i = 0; i < max_insns; ++i) {
        if (st.cia == kReturnSentinel) {
            out_ret = st.gpr[3];
            returned_cleanly = true;
            break;
        }
        if (!ppu.Step()) {
            if (st.trap_reason == PpuTrapReason::Halted) {
                out_ret = static_cast<uint64_t>(st.trap_info);
                returned_cleanly = true;
            } else {
                out_error = "PRX guest entry trapped before returning.";
            }
            break;
        }
    }
    if (!returned_cleanly && out_error.empty()) {
        out_error = "PRX guest entry exceeded instruction budget.";
    }

    st.cia = saved_cia;
    st.lr = saved_lr;
    st.gpr[3] = saved_r3;
    st.gpr[4] = saved_r4;
    st.trap_reason = saved_trap;
    st.trap_info = saved_trap_info;
    return returned_cleanly;
}

bool PrxLoader::StartModule(PpuInterpreter& ppu, uint32_t handle, uint64_t arg0, uint64_t arg1,
                            uint64_t& out_ret, std::string& out_error) {
    out_ret = 0;
    out_error.clear();
    auto it = modules_.find(handle);
    if (it == modules_.end() || it->second.state != PrxModuleState::Loaded) {
        out_error = "PRX module must be in Loaded state to start.";
        return false;
    }
    if (it->second.init_entry == 0) {
        it->second.state = PrxModuleState::Initialized;
        return true;
    }
    if (!ExecuteModuleEntry(ppu, handle, it->second.init_entry, arg0, arg1, out_ret, out_error)) {
        return false; // Rollback: stays Loaded
    }
    if (out_ret != 0) {
        out_error = "PRX module_start returned non-zero status.";
        return false; // Rollback: stays Loaded
    }
    it->second.state = PrxModuleState::Initialized;
    return true;
}

bool PrxLoader::StopModule(PpuInterpreter& ppu, uint32_t handle, uint64_t arg0, uint64_t arg1,
                           uint64_t& out_ret, std::string& out_error) {
    out_ret = 0;
    out_error.clear();
    auto it = modules_.find(handle);
    if (it == modules_.end() || it->second.state != PrxModuleState::Initialized) {
        out_error = "PRX module must be in Initialized state to stop.";
        return false;
    }
    if (it->second.fini_entry != 0) {
        if (!ExecuteModuleEntry(ppu, handle, it->second.fini_entry, arg0, arg1, out_ret, out_error)) {
            return false;
        }
    }
    it->second.state = PrxModuleState::Finalized;
    return true;
}

bool PrxLoader::UnloadModule(uint32_t handle, uint8_t* mem, uint32_t mem_size) {
    auto it = modules_.find(handle);
    if (it == modules_.end()) return false;
    if (mem && it->second.mapped_size > 0 &&
        static_cast<uint64_t>(it->second.load_base) + it->second.mapped_size <= mem_size) {
        std::memset(mem + it->second.load_base, 0, it->second.mapped_size);
    }
    modules_.erase(it);
    return true;
}

const PrxModule* PrxLoader::GetModule(uint32_t handle) const {
    auto it = modules_.find(handle);
    return it == modules_.end() ? nullptr : &it->second;
}

bool PrxLoader::ResolveExportGlobal(const std::string& symbol_name, uint32_t& out_addr,
                                    uint32_t* out_handle, uint32_t exclude_handle) const {
    for (const auto& [h, mod] : modules_) {
        if (h == exclude_handle) continue;
        auto it = mod.export_addresses.find(symbol_name);
        if (it != mod.export_addresses.end()) {
            out_addr = it->second;
            if (out_handle) *out_handle = h;
            return true;
        }
    }
    return false;
}

size_t PrxLoader::ResolveImportsAcrossModules(uint32_t handle, uint8_t* mem, uint32_t mem_size) {
    auto it = modules_.find(handle);
    if (it == modules_.end()) return 0;
    PrxModule& mod = it->second;
    std::vector<std::string> remaining;
    size_t resolved_count = 0;
    for (const auto& sym : mod.unresolved_symbols) {
        uint32_t addr = 0;
        if (ResolveExportGlobal(sym, addr, nullptr, handle)) {
            mod.resolved_imports[sym] = addr;
            ++resolved_count;
        } else {
            remaining.push_back(sym);
        }
    }
    mod.unresolved_symbols.swap(remaining);

    if (mem && mem_size > 0 && !mod.pending_relocs.empty()) {
        std::vector<PrxPendingReloc> still_pending;
        for (const auto& pr : mod.pending_relocs) {
            auto rit = mod.resolved_imports.find(pr.symbol);
            if (rit == mod.resolved_imports.end()) {
                still_pending.push_back(pr);
                continue;
            }
            const int64_t target = static_cast<int64_t>(rit->second) + pr.r_addend;
            bool patched = false;
            switch (pr.r_type) {
                case R_PPC64_REL24: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 4 <= mem_size) {
                        const int64_t delta = target - static_cast<int64_t>(pr.patch_addr);
                        if ((delta & 3) == 0 && delta >= -0x02000000LL && delta <= 0x01FFFFFCLL) {
                            const uint32_t orig = read_be32(mem + pr.patch_addr);
                            const uint32_t next = (orig & 0xFC000003u) | (static_cast<uint32_t>(delta) & 0x03FFFFFCu);
                            write_be32(mem + pr.patch_addr, next);
                            patched = true;
                        }
                    }
                    break;
                }
                case R_PPC64_ADDR64: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 8 <= mem_size) {
                        write_be64(mem + pr.patch_addr, static_cast<uint64_t>(target));
                        patched = true;
                    }
                    break;
                }
                case R_PPC64_ADDR32: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 4 <= mem_size) {
                        write_be32(mem + pr.patch_addr, static_cast<uint32_t>(target));
                        patched = true;
                    }
                    break;
                }
                case R_PPC64_REL32: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 4 <= mem_size) {
                        write_be32(mem + pr.patch_addr, static_cast<uint32_t>(target - static_cast<int64_t>(pr.patch_addr)));
                        patched = true;
                    }
                    break;
                }
                default:
                    break;
            }
            if (patched) {
                mod.relocs.applied++;
            } else {
                still_pending.push_back(pr);
            }
        }
        mod.pending_relocs.swap(still_pending);
    }

    return resolved_count;
}

size_t PrxLoader::ResolveImportsWithHle(uint32_t handle, HleModuleRegistry& hle,
                                        uint8_t* mem, uint32_t mem_size) {
    size_t resolved_count = ResolveImportsAcrossModules(handle, mem, mem_size);
    auto it = modules_.find(handle);
    if (it == modules_.end() || !mem || mem_size == 0) return resolved_count;
    PrxModule& mod = it->second;

    std::vector<std::string> remaining;
    for (const auto& sym : mod.unresolved_symbols) {
        std::string hle_mod;
        uint32_t hle_nid = 0;
        if (hle.FindBySymbolName(sym, hle_mod, hle_nid)) {
            const uint32_t stub_addr = hle.RegisterStub(hle_mod, hle_nid, mem, mem_size);
            if (stub_addr != 0) {
                mod.resolved_imports[sym] = stub_addr;
                ++resolved_count;
                continue;
            }
        }
        remaining.push_back(sym);
    }
    mod.unresolved_symbols.swap(remaining);

    if (!mod.pending_relocs.empty()) {
        std::vector<PrxPendingReloc> still_pending;
        for (const auto& pr : mod.pending_relocs) {
            auto rit = mod.resolved_imports.find(pr.symbol);
            if (rit == mod.resolved_imports.end()) {
                still_pending.push_back(pr);
                continue;
            }
            const int64_t target = static_cast<int64_t>(rit->second) + pr.r_addend;
            bool patched = false;
            switch (pr.r_type) {
                case R_PPC64_REL24: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 4 <= mem_size) {
                        const int64_t delta = target - static_cast<int64_t>(pr.patch_addr);
                        if ((delta & 3) == 0 && delta >= -0x02000000LL && delta <= 0x01FFFFFCLL) {
                            const uint32_t orig = read_be32(mem + pr.patch_addr);
                            const uint32_t next = (orig & 0xFC000003u) | (static_cast<uint32_t>(delta) & 0x03FFFFFCu);
                            write_be32(mem + pr.patch_addr, next);
                            patched = true;
                        }
                    }
                    break;
                }
                case R_PPC64_ADDR64: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 8 <= mem_size) {
                        write_be64(mem + pr.patch_addr, static_cast<uint64_t>(target));
                        patched = true;
                    }
                    break;
                }
                case R_PPC64_ADDR32: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 4 <= mem_size) {
                        write_be32(mem + pr.patch_addr, static_cast<uint32_t>(target));
                        patched = true;
                    }
                    break;
                }
                case R_PPC64_REL32: {
                    if (static_cast<uint64_t>(pr.patch_addr) + 4 <= mem_size) {
                        write_be32(mem + pr.patch_addr, static_cast<uint32_t>(target - static_cast<int64_t>(pr.patch_addr)));
                        patched = true;
                    }
                    break;
                }
                default:
                    break;
            }
            if (patched) {
                mod.relocs.applied++;
            } else {
                still_pending.push_back(pr);
            }
        }
        mod.pending_relocs.swap(still_pending);
    }

    return resolved_count;
}

size_t PrxLoader::ResolveAllImports(uint8_t* mem, uint32_t mem_size) {
    size_t total = 0;
    for (const auto& kv : modules_) {
        total += ResolveImportsAcrossModules(kv.first, mem, mem_size);
    }
    return total;
}

const PrxModule* PrxLoader::FindModuleByName(const std::string& name) const {
    for (const auto& kv : modules_) {
        if (kv.second.name == name) return &kv.second;
    }
    return nullptr;
}

std::vector<uint32_t> PrxLoader::ListLoadedHandles() const {
    std::vector<uint32_t> handles;
    handles.reserve(modules_.size());
    for (const auto& kv : modules_) {
        handles.push_back(kv.first);
    }
    return handles;
}

std::vector<std::string> PrxLoader::GetUnresolvedSymbols(uint32_t handle) const {
    auto it = modules_.find(handle);
    if (it == modules_.end()) return {};
    return it->second.unresolved_symbols;
}

size_t PrxLoader::GetExportCount(uint32_t handle) const {
    auto it = modules_.find(handle);
    if (it == modules_.end()) return 0;
    return it->second.exported_symbols.size();
}

uint64_t PrxLoader::GetTotalRelocationsApplied() const {
    uint64_t total = 0;
    for (const auto& kv : modules_) {
        total += kv.second.relocs.applied;
    }
    return total;
}

bool PrxLoader::HasUnresolvedSymbols() const {
    for (const auto& kv : modules_) {
        if (!kv.second.unresolved_symbols.empty()) return true;
    }
    return false;
}

void PrxLoader::Clear() {
    modules_.clear();
}

} // namespace rpcs3_wasm
