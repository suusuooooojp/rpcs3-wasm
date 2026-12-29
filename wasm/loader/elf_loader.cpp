#include "loader/elf_loader.h"
#include "platform/platform_runtime.h"

#include <cstring>

namespace rpcs3_wasm {

namespace {
constexpr uint32_t PT_LOAD = 1u;
constexpr uint16_t EM_PPC64 = 21u;
constexpr uint8_t  ELFCLASS64 = 2u;
constexpr uint8_t  ELFDATA2MSB = 2u;
} // namespace

bool Elf64Loader::IsSelfMagic(const uint8_t* data, size_t size) {
    return size >= 4 && data[0] == 'S' && data[1] == 'C' && data[2] == 'E' && data[3] == 0;
}

ElfLoadResult Elf64Loader::LoadIntoPpu(PpuInterpreter& ppu, const uint8_t* data, size_t size) {
    ElfLoadResult res;
    if (!data || size < 4) {
        res.error = "File too small to be a valid ELF64 binary (< 4 bytes).";
        return res;
    }

    if (IsSelfMagic(data, size)) {
        res.is_encrypted_self = true;
        res.error = "Encrypted SELF/SPRX detected (SCE\\0). DRM/decryption bypass is intentionally not implemented.";
        return res;
    }

    if (size < 64) {
        res.error = "File too small to be a valid ELF64 binary (< 64 bytes).";
        return res;
    }

    if (data[0] != 0x7F || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') {
        res.error = "Invalid ELF magic header.";
        return res;
    }
    if (data[4] != ELFCLASS64 || data[5] != ELFDATA2MSB) {
        res.error = "Unsupported ELF format (expected ELF64 big-endian).";
        return res;
    }

    const uint16_t e_machine = read_be16(data + 18);
    if (e_machine != EM_PPC64) {
        res.error = "Unsupported ELF machine architecture (expected EM_PPC64 = 21).";
        return res;
    }

    const uint64_t e_entry = read_be64(data + 24);
    const uint64_t e_phoff = read_be64(data + 32);
    const uint16_t e_phentsize = read_be16(data + 54);
    const uint16_t e_phnum = read_be16(data + 56);

    res.raw_entry = e_entry;

    if (e_phnum == 0 || e_phentsize < 56 || e_phoff + static_cast<uint64_t>(e_phnum) * e_phentsize > size) {
        res.error = "Invalid ELF program header table bounds.";
        return res;
    }

    const uint32_t mem_size = ppu.MemorySize();
    uint8_t* mem = ppu.MemoryData();

    for (uint16_t i = 0; i < e_phnum; ++i) {
        const uint8_t* ph = data + e_phoff + static_cast<size_t>(i) * e_phentsize;
        ElfSegmentInfo seg;
        seg.type = read_be32(ph + 0);
        seg.flags = read_be32(ph + 4);
        seg.file_offset = read_be64(ph + 8);
        seg.vaddr = read_be64(ph + 16);
        seg.file_size = read_be64(ph + 32);
        seg.mem_size = read_be64(ph + 40);
        res.segments.push_back(seg);

        if (seg.type != PT_LOAD) continue;
        if (seg.file_offset + seg.file_size > size) {
            res.error = "PT_LOAD segment exceeds input file size.";
            return res;
        }
        if (seg.vaddr + seg.mem_size > mem_size || seg.vaddr + seg.mem_size < seg.vaddr) {
            res.error = "PT_LOAD segment exceeds allocated PPU memory window.";
            return res;
        }

        if (seg.file_size > 0) {
            std::memcpy(mem + seg.vaddr, data + seg.file_offset, static_cast<size_t>(seg.file_size));
        }
        if (seg.mem_size > seg.file_size) {
            std::memset(mem + seg.vaddr + seg.file_size, 0, static_cast<size_t>(seg.mem_size - seg.file_size));
        }
        res.loaded_bytes += static_cast<uint32_t>(seg.mem_size);
    }

    // Resolve PS3 OPD (Official Procedure Descriptor) if entry points to valid memory holding (code_ptr, toc_ptr).
    res.resolved_entry_pc = static_cast<uint32_t>(e_entry);
    if (e_entry + 16 <= mem_size) {
        const uint64_t opd_pc = read_be64(mem + e_entry);
        const uint64_t opd_toc = read_be64(mem + e_entry + 8);
        if (opd_pc > 0 && opd_pc < mem_size) {
            res.resolved_entry_pc = static_cast<uint32_t>(opd_pc);
            res.resolved_toc_r2 = static_cast<uint32_t>(opd_toc);
        }
    }

    ppu.State().cia = res.resolved_entry_pc;
    ppu.State().gpr[2] = res.resolved_toc_r2;
    ppu.ClearDecodeCache();
    res.success = true;
    return res;
}

} // namespace rpcs3_wasm
