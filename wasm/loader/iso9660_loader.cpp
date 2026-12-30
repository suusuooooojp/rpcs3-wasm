#include "loader/iso9660_loader.h"

#include "loader/elf_loader.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace rpcs3_wasm {
namespace {

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string TrimTrailingSpaces(const char* src, size_t len) {
    size_t end = len;
    while (end > 0 && (src[end - 1] == ' ' || src[end - 1] == '\0')) {
        --end;
    }
    return std::string(src, end);
}

std::string NormalizeIsoName(const uint8_t* id, uint8_t len) {
    std::string name(reinterpret_cast<const char*>(id), len);
    const size_t semi = name.find(';');
    if (semi != std::string::npos) {
        name.resize(semi);
    }
    while (!name.empty() && name.back() == '.') {
        name.pop_back();
    }
    return name;
}

std::string NormalizeQueryPath(const std::string& p) {
    size_t start = 0;
    while (start < p.size() && p[start] == '/') {
        ++start;
    }
    std::string out = p.substr(start);
    const size_t semi = out.find(';');
    if (semi != std::string::npos) {
        out.resize(semi);
    }
    return ToLowerAscii(out);
}

bool EndsWithLower(const std::string& value, const char* suffix) {
    const std::string lv = ToLowerAscii(value);
    const std::string ls = suffix;
    if (lv.size() < ls.size()) return false;
    return lv.compare(lv.size() - ls.size(), ls.size(), ls) == 0;
}

} // namespace

bool Iso9660Reader::IsIso9660(const uint8_t* data, size_t size) {
    if (!data || size < (kPvdStartSector + 1u) * kSectorSize) {
        return false;
    }
    for (uint32_t i = 0; i < kMaxPvdScanSectors; ++i) {
        const size_t sector_off = static_cast<size_t>(kPvdStartSector + i) * kSectorSize;
        if (sector_off + kSectorSize > size) {
            return false;
        }
        const uint8_t* vd = data + sector_off;
        if (std::memcmp(vd + 1, "CD001", 5) != 0 || vd[6] != 0x01u) {
            return false;
        }
        if (vd[0] == 0x01u) {
            return true; // Primary Volume Descriptor
        }
        if (vd[0] == 0xFFu) {
            return false; // Volume Descriptor Set Terminator
        }
    }
    return false;
}

bool Iso9660Reader::Parse(const uint8_t* data, size_t size, std::string* error) {
    data_ = nullptr;
    size_ = 0;
    volume_id_.clear();
    entries_.clear();

    if (!data || size < (kPvdStartSector + 1u) * kSectorSize) {
        if (error) *error = "ISO image is empty or smaller than 17 sectors (34 KiB).";
        return false;
    }

    const uint8_t* pvd = nullptr;
    for (uint32_t i = 0; i < kMaxPvdScanSectors; ++i) {
        const size_t sector_off = static_cast<size_t>(kPvdStartSector + i) * kSectorSize;
        if (sector_off + kSectorSize > size) break;
        const uint8_t* vd = data + sector_off;
        if (std::memcmp(vd + 1, "CD001", 5) != 0 || vd[6] != 0x01u) {
            break;
        }
        if (vd[0] == 0x01u) {
            pvd = vd;
            break;
        }
        if (vd[0] == 0xFFu) {
            break;
        }
    }

    if (!pvd) {
        if (error) *error = "Invalid ISO9660 image: Primary Volume Descriptor (CD001) not found.";
        return false;
    }

    volume_id_ = TrimTrailingSpaces(reinterpret_cast<const char*>(pvd + 40), 32);

    const uint8_t* root_rec = pvd + 156;
    const uint8_t root_len = root_rec[0];
    if (root_len < 34) {
        if (error) *error = "Invalid ISO9660 root directory record.";
        return false;
    }
    const uint32_t root_lba = ReadLe32(root_rec + 2);
    const uint32_t root_size = ReadLe32(root_rec + 10);

    data_ = data;
    size_ = size;

    std::vector<uint32_t> visited_lbas;
    if (!ParseDirectory(root_lba, root_size, "", 0, visited_lbas)) {
        if (error) *error = "Failed to parse ISO9660 root directory (out-of-bounds extent).";
        data_ = nullptr;
        size_ = 0;
        entries_.clear();
        return false;
    }
    return true;
}

bool Iso9660Reader::ParseDirectory(uint32_t lba,
                                   uint32_t dir_size,
                                   const std::string& prefix,
                                   int depth,
                                   std::vector<uint32_t>& visited_lbas) {
    if (depth > kMaxDirDepth || entries_.size() >= kMaxEntries) {
        return true;
    }
    if (std::find(visited_lbas.begin(), visited_lbas.end(), lba) != visited_lbas.end()) {
        return true; // Guard against cyclic directory records
    }
    const uint64_t start_off = static_cast<uint64_t>(lba) * kSectorSize;
    if (start_off > size_ || dir_size > size_ - start_off) {
        return false;
    }
    visited_lbas.push_back(lba);

    uint64_t pos = 0;
    while (pos < dir_size && entries_.size() < kMaxEntries) {
        const size_t abs_off = static_cast<size_t>(start_off + pos);
        const uint8_t rec_len = data_[abs_off];
        if (rec_len == 0) {
            // Padding until next 2048-byte sector boundary
            const uint64_t next_sector = ((pos / kSectorSize) + 1u) * kSectorSize;
            if (next_sector <= pos) break;
            pos = next_sector;
            continue;
        }
        if (rec_len < 34 || pos + rec_len > dir_size) {
            return false;
        }
        const uint8_t* rec = data_ + abs_off;
        const uint32_t entry_lba = ReadLe32(rec + 2);
        const uint32_t entry_size = ReadLe32(rec + 10);
        const uint8_t flags = rec[25];
        const uint8_t id_len = rec[32];
        if (33u + id_len > rec_len) {
            return false;
        }

        const bool is_dir = (flags & 0x02u) != 0u;
        const bool is_dot = (id_len == 1u && (rec[33] == 0x00u || rec[33] == 0x01u));
        if (!is_dot && id_len > 0) {
            const std::string name = NormalizeIsoName(rec + 33, id_len);
            if (!name.empty()) {
                IsoFileEntry entry;
                entry.path = prefix.empty() ? name : (prefix + "/" + name);
                entry.lba = entry_lba;
                entry.size = entry_size;
                entry.is_dir = is_dir;
                entries_.push_back(entry);

                if (is_dir) {
                    if (!ParseDirectory(entry_lba, entry_size, entry.path, depth + 1, visited_lbas)) {
                        return false;
                    }
                }
            }
        }
        pos += rec_len;
    }
    return true;
}

bool Iso9660Reader::FindFile(const std::string& path, IsoFileEntry& out) const {
    const std::string target = NormalizeQueryPath(path);
    for (const auto& e : entries_) {
        if (!e.is_dir && NormalizeQueryPath(e.path) == target) {
            out = e;
            return true;
        }
    }
    return false;
}

bool Iso9660Reader::ReadFile(const IsoFileEntry& entry,
                             std::vector<uint8_t>& out,
                             size_t max_bytes) const {
    out.clear();
    if (!data_ || entry.is_dir || entry.size > max_bytes) {
        return false;
    }
    const uint64_t offset = static_cast<uint64_t>(entry.lba) * kSectorSize;
    if (offset > size_ || entry.size > size_ - offset) {
        return false;
    }
    out.assign(data_ + offset, data_ + offset + entry.size);
    return true;
}

bool Iso9660Reader::FindBootExecutable(IsoFileEntry& out) const {
    if (FindFile("PS3_GAME/USRDIR/EBOOT.BIN", out)) return true;
    if (FindFile("PS3_GAME/USRDIR/BOOT.BIN", out)) return true;
    for (const auto& e : entries_) {
        if (!e.is_dir && EndsWithLower(e.path, ".elf")) {
            out = e;
            return true;
        }
    }
    return false;
}

IsoLoadResult Iso9660Reader::LoadBootElfIntoPpu(PpuInterpreter& ppu,
                                                const uint8_t* iso_data,
                                                size_t iso_size) {
    IsoLoadResult result;
    Iso9660Reader reader;
    if (!reader.Parse(iso_data, iso_size, &result.error)) {
        return result;
    }

    IsoFileEntry boot;
    if (!reader.FindBootExecutable(boot)) {
        result.boot_file_not_found = true;
        result.error = "No boot executable (PS3_GAME/USRDIR/EBOOT.BIN or *.elf) found in ISO9660 image.";
        return result;
    }
    result.boot_path = boot.path;

    std::vector<uint8_t> exe_bytes;
    if (!reader.ReadFile(boot, exe_bytes, kMaxBootFileBytes)) {
        result.error = "Boot executable in ISO is out-of-bounds or exceeds the 64 MiB safety limit: " + boot.path;
        return result;
    }

    // Strict policy: encrypted SCE\0 SELF/SPRX is NEVER decrypted and always rejected.
    const ElfLoadResult elf_res = Elf64Loader::LoadIntoPpu(ppu, exe_bytes.data(), exe_bytes.size());
    if (!elf_res.success) {
        result.is_encrypted_self = elf_res.is_encrypted_self;
        result.error = elf_res.error;
        return result;
    }

    result.success = true;
    result.entry_point = elf_res.resolved_entry_pc;
    return result;
}

} // namespace rpcs3_wasm
