#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rpcs3_wasm {

struct ElfSegmentInfo {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t file_offset = 0;
    uint64_t vaddr = 0;
    uint64_t file_size = 0;
    uint64_t mem_size = 0;
};

struct ElfLoadResult {
    bool success = false;
    bool is_encrypted_self = false;
    uint64_t raw_entry = 0;
    uint32_t resolved_entry_pc = 0;
    uint32_t resolved_toc_r2 = 0;
    uint32_t loaded_bytes = 0;
    std::vector<ElfSegmentInfo> segments;
    std::string error;
};

// Big-endian ELF64 PowerPC64 (EM_PPC64 = 21) loader for legally owned unencrypted homebrew ELFs.
// Encrypted SELF files ("SCE\0") are explicitly detected and rejected (no DRM bypass).
class Elf64Loader {
public:
    static ElfLoadResult LoadIntoPpu(PpuInterpreter& ppu, const uint8_t* data, size_t size);
    static bool IsSelfMagic(const uint8_t* data, size_t size);
};

} // namespace rpcs3_wasm
