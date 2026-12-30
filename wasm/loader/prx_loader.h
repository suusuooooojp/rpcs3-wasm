#pragma once

#include "loader/hle_subsystems.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm {

class PpuInterpreter;

struct PrxSectionInfo {
    std::string name;
    uint32_t type = 0;
    uint64_t flags = 0;
    uint64_t addr = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint64_t align = 0;
};

struct PrxRelocationStats {
    uint32_t applied = 0;
    uint32_t unsupported = 0;
    std::vector<uint32_t> unsupported_types;
};

enum class PrxModuleState : uint32_t {
    Unloaded = 0,
    Loaded = 1,
    Initialized = 2,
    Finalized = 3
};

struct PrxPendingReloc {
    std::string symbol;
    uint32_t patch_addr = 0;
    uint32_t r_type = 0;
    int64_t r_addend = 0;
};

struct PrxModule {
    uint32_t handle = 0;
    uint32_t load_base = 0;
    uint32_t mapped_size = 0;
    uint16_t elf_type = 0;
    bool loaded = false;
    PrxModuleState state = PrxModuleState::Unloaded;
    uint32_t init_entry = 0;
    uint32_t fini_entry = 0;
    std::string name;
    std::vector<PrxSectionInfo> sections;
    std::vector<std::string> exported_symbols;
    std::unordered_map<std::string, uint32_t> export_addresses;
    std::unordered_map<std::string, uint32_t> resolved_imports;
    std::vector<PrxPendingReloc> pending_relocs;
    std::vector<std::string> unresolved_symbols;
    PrxRelocationStats relocs;
};

struct PrxLoadResult {
    bool success = false;
    bool is_encrypted_self = false;
    uint32_t handle = 0;
    PrxModule module;
    std::string error;
};

struct HleStubEntry {
    std::string module;
    uint32_t nid = 0;
    uint32_t stub_addr = 0;
};

// HLE NID-based function registry (matching RPCS3's module/NID resolution model).
// Does not fabricate fake NIDs; unresolved imports are recorded for diagnostics.
class HleModuleRegistry {
public:
    using HleFn = std::function<int64_t(uint64_t r3, uint64_t r4, uint64_t r5, uint64_t r6)>;

    static constexpr uint32_t kHleStubBase = 0x001E0000u;
    static constexpr uint32_t kHleStubLimit = 0x001F0000u;
    static constexpr uint32_t kHleStubSize = 8u; // [sc, blr]

    void RegisterFunction(const std::string& module_name, uint32_t nid, const std::string& symbol_name, HleFn fn);
    void RegisterCoreModules();
    bool HasFunction(const std::string& module_name, uint32_t nid) const;
    std::string FindSymbolName(const std::string& module_name, uint32_t nid) const;
    bool FindBySymbolName(const std::string& symbol_name, std::string& out_module, uint32_t& out_nid) const;
    uint32_t RegisterStub(const std::string& module_name, uint32_t nid, uint8_t* mem, uint32_t mem_size);
    const HleStubEntry* FindStubByAddr(uint32_t addr) const;
    void ReemitStubs(uint8_t* mem, uint32_t mem_size) const;
    int64_t Invoke(const std::string& module_name, uint32_t nid,
                   uint64_t r3, uint64_t r4, uint64_t r5, uint64_t r6, bool& resolved);
    void Clear();

    size_t RegisteredCount() const { return entries_.size(); }
    size_t StubCount() const { return stubs_by_addr_.size(); }
    const std::vector<std::string>& UnresolvedLog() const { return unresolved_log_; }
    HleGcmFifoState& GcmFifo() { return gcm_fifo_; }
    const HleGcmFifoState& GcmFifo() const { return gcm_fifo_; }
    HleSpursScheduler& SpursScheduler() { return spurs_sched_; }
    const HleSpursScheduler& SpursScheduler() const { return spurs_sched_; }

private:
    struct Entry {
        std::string name;
        HleFn fn;
    };
    static std::string MakeKey(const std::string& mod, uint32_t nid);
    std::unordered_map<std::string, Entry> entries_;
    std::unordered_map<std::string, std::pair<std::string, uint32_t>> sym_to_mod_nid_;
    std::unordered_map<uint32_t, HleStubEntry> stubs_by_addr_;
    std::unordered_map<std::string, uint32_t> stub_addrs_by_key_;
    uint32_t next_stub_addr_ = kHleStubBase;
    std::unordered_map<uint32_t, bool> loaded_sysmodules_;
    std::unordered_map<uint32_t, bool> audio_ports_open_;
    std::unordered_map<uint32_t, bool> audio_ports_running_;
    std::unordered_map<uint32_t, uint64_t> sysutil_callbacks_;
    bool gcm_flip_pending_ = false;
    uint32_t gcm_flip_mode_ = 0;
    HleGcmFifoState gcm_fifo_;
    HleSpursScheduler spurs_sched_;
    bool audio_initialized_ = false;
    uint32_t next_audio_port_ = 0;
    bool pad_initialized_ = false;
    bool netctl_initialized_ = false;
    std::vector<std::string> unresolved_log_;
};

// Unencrypted big-endian ELF64/PRX loader (EM_PPC64 = 21).
// Encrypted SPRX/SELF ("SCE\0") files are explicitly rejected without DRM bypass.
class PrxLoader {
public:
    PrxLoadResult LoadModule(uint8_t* mem, uint32_t mem_size, uint32_t load_base,
                             const uint8_t* data, size_t size, const std::string& name = "");
    bool ResolveExport(uint32_t handle, const std::string& symbol_name, uint32_t& out_addr) const;
    bool ResolveExportGlobal(const std::string& symbol_name, uint32_t& out_addr,
                             uint32_t* out_handle = nullptr, uint32_t exclude_handle = 0) const;
    size_t ResolveImportsAcrossModules(uint32_t handle, uint8_t* mem = nullptr, uint32_t mem_size = 0);
    size_t ResolveImportsWithHle(uint32_t handle, HleModuleRegistry& hle, uint8_t* mem = nullptr, uint32_t mem_size = 0);
    size_t ResolveAllImports(uint8_t* mem = nullptr, uint32_t mem_size = 0);
    bool InitializeModule(uint32_t handle);
    bool FinalizeModule(uint32_t handle);
    bool ExecuteModuleEntry(PpuInterpreter& ppu, uint32_t handle, uint32_t entry_addr,
                            uint64_t arg0, uint64_t arg1, uint64_t& out_ret, std::string& out_error,
                            uint64_t max_insns = 100000ULL);
    bool StartModule(PpuInterpreter& ppu, uint32_t handle, uint64_t arg0, uint64_t arg1,
                     uint64_t& out_ret, std::string& out_error);
    bool StopModule(PpuInterpreter& ppu, uint32_t handle, uint64_t arg0, uint64_t arg1,
                    uint64_t& out_ret, std::string& out_error);
    bool UnloadModule(uint32_t handle, uint8_t* mem, uint32_t mem_size);
    const PrxModule* GetModule(uint32_t handle) const;
    const PrxModule* FindModuleByName(const std::string& name) const;
    std::vector<uint32_t> ListLoadedHandles() const;
    std::vector<std::string> GetUnresolvedSymbols(uint32_t handle) const;
    size_t GetExportCount(uint32_t handle) const;
    uint64_t GetTotalRelocationsApplied() const;
    bool HasUnresolvedSymbols() const;
    size_t LoadedModuleCount() const { return modules_.size(); }
    void Clear();

private:
    uint32_t next_handle_ = 1;
    std::unordered_map<uint32_t, PrxModule> modules_;
};

} // namespace rpcs3_wasm
