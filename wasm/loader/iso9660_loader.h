#pragma once

#include "cpu/ppu_interpreter.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rpcs3_wasm {

struct IsoFileEntry {
    std::string path;   // Normalized path without leading slash or ';1' suffix
    uint32_t lba = 0;   // Starting 2048-byte logical block address
    uint32_t size = 0;  // File size in bytes
    bool is_dir = false;
};

struct IsoLoadResult {
    bool success = false;
    bool is_encrypted_self = false;
    bool boot_file_not_found = false;
    std::string boot_path;
    uint64_t entry_point = 0;
    std::string error;
};

// Pure-C++ ISO9660 reader for unencrypted homebrew PS3 disc images.
// Encrypted SELF/SPRX executables (SCE\0) inside .iso / .iso.dec are ALWAYS rejected.
class Iso9660Reader {
public:
    static constexpr size_t kSectorSize = 2048;
    static constexpr uint32_t kPvdStartSector = 16;
    static constexpr uint32_t kMaxPvdScanSectors = 16;
    static constexpr size_t kMaxBootFileBytes = 64u * 1024u * 1024u;
    static constexpr size_t kMaxEntries = 4096;
    static constexpr int kMaxDirDepth = 16;

    // Quick magic check for ISO9660 Primary Volume Descriptor at sector 16.
    static bool IsIso9660(const uint8_t* data, size_t size);

    // Parse PVD and enumerate directory tree. Returns false on invalid/truncated ISO.
    bool Parse(const uint8_t* data, size_t size, std::string* error = nullptr);

    const std::string& VolumeId() const { return volume_id_; }
    const std::vector<IsoFileEntry>& Entries() const { return entries_; }

    // Case-insensitive lookup by normalized path (e.g., "PS3_GAME/USRDIR/EBOOT.BIN").
    bool FindFile(const std::string& path, IsoFileEntry& out) const;

    // Read file bytes with strict bounds and max_bytes checking.
    bool ReadFile(const IsoFileEntry& entry,
                  std::vector<uint8_t>& out,
                  size_t max_bytes = kMaxBootFileBytes) const;

    // Locate PS3_GAME/USRDIR/EBOOT.BIN, BOOT.BIN, or fallback *.elf.
    bool FindBootExecutable(IsoFileEntry& out) const;

    // Convenience helper: parse ISO, locate boot executable, and load unencrypted ELF64 into PPU.
    static IsoLoadResult LoadBootElfIntoPpu(PpuInterpreter& ppu,
                                            const uint8_t* iso_data,
                                            size_t iso_size);

private:
    bool ParseDirectory(uint32_t lba,
                        uint32_t size,
                        const std::string& prefix,
                        int depth,
                        std::vector<uint32_t>& visited_lbas);

    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    std::string volume_id_;
    std::vector<IsoFileEntry> entries_;
};

} // namespace rpcs3_wasm
