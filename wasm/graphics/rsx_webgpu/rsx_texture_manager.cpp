#include "graphics/rsx_webgpu/rsx_texture_manager.h"
#include "platform/memory_budget.h"

#include <algorithm>
#include <climits>
#include <vector>

namespace rpcs3_wasm::rsx {

RsxTextureManager::RsxTextureManager() {
    MemoryBudget::Instance().RegisterEvictionCallback(
        "rsx_texture_cache",
        [this](uint64_t needed) -> uint64_t {
            return this->EvictLRU(needed);
        });
}

RsxTextureManager::~RsxTextureManager() {
    MemoryBudget::Instance().UnregisterEvictionCallback("rsx_texture_cache");
    Clear();
}

uint64_t RsxTextureManager::EstimateBytes(uint32_t w, uint32_t h, uint32_t mips, RsxTextureFormat fmt) const {
    uint64_t bpp = 4;
    switch (fmt) {
        case RsxTextureFormat::B8: bpp = 1; break;
        case RsxTextureFormat::G8B8:
        case RsxTextureFormat::A1R5G5B5:
        case RsxTextureFormat::A4R4G4B4:
        case RsxTextureFormat::R5G6B5:
        case RsxTextureFormat::D16:
        case RsxTextureFormat::D1R5G5B5:
        case RsxTextureFormat::R5G5B5A1:
        case RsxTextureFormat::HILO8: bpp = 2; break;
        case RsxTextureFormat::W16_Z16_Y16_X16_FLOAT: bpp = 8; break;
        case RsxTextureFormat::W32_Z32_Y32_X32_FLOAT: bpp = 16; break;
        default: bpp = 4; break;
    }
    uint64_t total = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * bpp;
    if (mips > 1) {
        total = (total * 4ULL) / 3ULL;
    }
    return total;
}

bool RsxTextureManager::RegisterTexture(uint32_t offset, uint32_t width, uint32_t height,
                                        uint32_t mipmaps, RsxTextureFormat format, uint64_t frame) {
    RsxTextureEntry entry;
    entry.offset = offset;
    entry.width = width;
    entry.height = height;
    entry.mipmaps = std::max(1u, mipmaps);
    entry.format = format;
    entry.estimated_bytes = EstimateBytes(width, height, entry.mipmaps, format);
    entry.last_used_frame = frame;
    entry.uploaded = false;
    entries_[offset] = std::move(entry);
    return true;
}

bool RsxTextureManager::EnsureUploaded(uint32_t offset, uint64_t frame, bool supports_bc_textures) {
    auto it = entries_.find(offset);
    if (it == entries_.end()) return false;
    auto& e = it->second;
    e.last_used_frame = frame;
    if (e.uploaded) return true;

    e.needs_cpu_decode = false;
    switch (e.format) {
        case RsxTextureFormat::COMPRESSED_DXT1:
            e.webgpu_format = supports_bc_textures ? "bc1-rgba-unorm" : "rgba8unorm";
            e.needs_cpu_decode = !supports_bc_textures;
            break;
        case RsxTextureFormat::COMPRESSED_DXT23:
            e.webgpu_format = supports_bc_textures ? "bc2-rgba-unorm" : "rgba8unorm";
            e.needs_cpu_decode = !supports_bc_textures;
            break;
        case RsxTextureFormat::COMPRESSED_DXT45:
            e.webgpu_format = supports_bc_textures ? "bc3-rgba-unorm" : "rgba8unorm";
            e.needs_cpu_decode = !supports_bc_textures;
            break;
        case RsxTextureFormat::B8:
            e.webgpu_format = "r8unorm";
            break;
        case RsxTextureFormat::G8B8:
        case RsxTextureFormat::HILO8:
            e.webgpu_format = "rg8unorm";
            break;
        case RsxTextureFormat::D16:
            e.webgpu_format = "depth16unorm";
            break;
        case RsxTextureFormat::X32_FLOAT:
            e.webgpu_format = "r32float";
            break;
        case RsxTextureFormat::W16_Z16_Y16_X16_FLOAT:
            e.webgpu_format = "rgba16float";
            break;
        case RsxTextureFormat::W32_Z32_Y32_X32_FLOAT:
            e.webgpu_format = "rgba32float";
            break;
        case RsxTextureFormat::D24S8:
            e.webgpu_format = "depth24plus-stencil8";
            break;
        case RsxTextureFormat::A1R5G5B5:
        case RsxTextureFormat::A4R4G4B4:
        case RsxTextureFormat::R5G6B5:
        case RsxTextureFormat::D1R5G5B5:
        case RsxTextureFormat::R5G5B5A1:
            e.webgpu_format = "rgba8unorm";
            e.needs_cpu_decode = true;
            break;
        default:
            e.webgpu_format = "rgba8unorm";
            break;
    }

    if (!MemoryBudget::Instance().TryReserve(MemoryCategory::GpuResource, e.estimated_bytes)) {
        return false;
    }
    uploaded_bytes_ += e.estimated_bytes;
    e.uploaded = true;
    return true;
}

const RsxTextureEntry* RsxTextureManager::Find(uint32_t offset) const {
    auto it = entries_.find(offset);
    return it == entries_.end() ? nullptr : &it->second;
}

uint64_t RsxTextureManager::EvictLRU(uint64_t bytes_needed) {
    std::vector<std::pair<uint64_t, uint32_t>> candidates;
    for (const auto& [offset, entry] : entries_) {
        if (entry.uploaded) {
            candidates.push_back({entry.last_used_frame, offset});
        }
    }
    std::sort(candidates.begin(), candidates.end());

    uint64_t freed = 0;
    for (const auto& [_, offset] : candidates) {
        if (freed >= bytes_needed) break;
        auto it = entries_.find(offset);
        if (it != entries_.end() && it->second.uploaded) {
            const uint64_t b = it->second.estimated_bytes;
            it->second.uploaded = false;
            freed += b;
            uploaded_bytes_ = (uploaded_bytes_ >= b) ? (uploaded_bytes_ - b) : 0;
            MemoryBudget::Instance().Release(MemoryCategory::GpuResource, b);
        }
    }
    return freed;
}

void RsxTextureManager::Clear() {
    if (uploaded_bytes_ > 0) {
        MemoryBudget::Instance().Release(MemoryCategory::GpuResource, uploaded_bytes_);
    }
    uploaded_bytes_ = 0;
    entries_.clear();
}

bool RsxTextureManager::DeswizzleRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height) {
    if (!src || !dst || width == 0u || height == 0u) return false;
    if ((width & (width - 1u)) != 0u || (height & (height - 1u)) != 0u) return false;

    uint32_t log_w = 0, log_h = 0;
    for (uint32_t w = width; w > 1u; w >>= 1u) log_w++;
    for (uint32_t h = height; h > 1u; h >>= 1u) log_h++;

    uint32_t x_mask = 0, y_mask = 0;
    uint32_t bit = 0;
    const uint32_t max_log = log_w > log_h ? log_w : log_h;
    for (uint32_t i = 0; i < max_log; ++i) {
        if (i < log_w) x_mask |= (1u << bit++);
        if (i < log_h) y_mask |= (1u << bit++);
    }
    (void)x_mask;
    (void)y_mask;

    auto morton = [&](uint32_t x, uint32_t y) -> uint32_t {
        uint32_t idx = 0;
        uint32_t out_bit = 0;
        for (uint32_t i = 0; i < max_log; ++i) {
            if (i < log_w) idx |= ((x >> i) & 1u) << out_bit++;
            if (i < log_h) idx |= ((y >> i) & 1u) << out_bit++;
        }
        return idx;
    };

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t si = morton(x, y) * 4u;
            const uint32_t di = (y * width + x) * 4u;
            dst[di + 0u] = src[si + 0u];
            dst[di + 1u] = src[si + 1u];
            dst[di + 2u] = src[si + 2u];
            dst[di + 3u] = src[si + 3u];
        }
    }
    return true;
}

void RsxTextureManager::ConvertArgbToRgba8(const uint8_t* src, uint8_t* dst, uint32_t pixel_count) {
    if (!src || !dst) return;
    for (uint32_t i = 0; i < pixel_count; ++i) {
        const uint32_t o = i * 4u;
        const uint8_t a = src[o + 0u];
        const uint8_t r = src[o + 1u];
        const uint8_t g = src[o + 2u];
        const uint8_t b = src[o + 3u];
        dst[o + 0u] = r;
        dst[o + 1u] = g;
        dst[o + 2u] = b;
        dst[o + 3u] = a;
    }
}

bool RsxTextureManager::DecodeDxt1ToRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height) {
    if (!src || !dst || width == 0u || height == 0u) return false;
    const uint32_t blocks_x = (width + 3u) / 4u;
    const uint32_t blocks_y = (height + 3u) / 4u;

    auto unpack_rgb565 = [](uint16_t c, uint8_t out[3]) {
        const uint8_t r5 = static_cast<uint8_t>((c >> 11) & 0x1Fu);
        const uint8_t g6 = static_cast<uint8_t>((c >> 5) & 0x3Fu);
        const uint8_t b5 = static_cast<uint8_t>(c & 0x1Fu);
        out[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        out[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        out[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    };

    for (uint32_t by = 0; by < blocks_y; ++by) {
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            const uint8_t* blk = src + (by * blocks_x + bx) * 8u;
            const uint16_t c0 = static_cast<uint16_t>(blk[0] | (blk[1] << 8));
            const uint16_t c1 = static_cast<uint16_t>(blk[2] | (blk[3] << 8));
            const uint32_t lut = static_cast<uint32_t>(blk[4]) |
                                 (static_cast<uint32_t>(blk[5]) << 8) |
                                 (static_cast<uint32_t>(blk[6]) << 16) |
                                 (static_cast<uint32_t>(blk[7]) << 24);

            uint8_t pal[4][4] = {};
            unpack_rgb565(c0, pal[0]); pal[0][3] = 255u;
            unpack_rgb565(c1, pal[1]); pal[1][3] = 255u;
            if (c0 > c1) {
                for (int ch = 0; ch < 3; ++ch) {
                    pal[2][ch] = static_cast<uint8_t>((2u * pal[0][ch] + pal[1][ch]) / 3u);
                    pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2u * pal[1][ch]) / 3u);
                }
                pal[2][3] = 255u;
                pal[3][3] = 255u;
            } else {
                for (int ch = 0; ch < 3; ++ch) {
                    pal[2][ch] = static_cast<uint8_t>((pal[0][ch] + pal[1][ch]) / 2u);
                    pal[3][ch] = 0u;
                }
                pal[2][3] = 255u;
                pal[3][3] = 0u;
            }

            for (uint32_t py = 0; py < 4u; ++py) {
                const uint32_t y = by * 4u + py;
                if (y >= height) continue;
                for (uint32_t px = 0; px < 4u; ++px) {
                    const uint32_t x = bx * 4u + px;
                    if (x >= width) continue;
                    const uint32_t idx = (lut >> ((py * 4u + px) * 2u)) & 0x3u;
                    const uint32_t di = (y * width + x) * 4u;
                    dst[di + 0u] = pal[idx][0];
                    dst[di + 1u] = pal[idx][1];
                    dst[di + 2u] = pal[idx][2];
                    dst[di + 3u] = pal[idx][3];
                }
            }
        }
    }
    return true;
}

bool RsxTextureManager::DecodeDxt23ToRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height) {
    if (!src || !dst || width == 0u || height == 0u) return false;
    const uint32_t blocks_x = (width + 3u) / 4u;
    const uint32_t blocks_y = (height + 3u) / 4u;

    auto unpack_rgb565 = [](uint16_t c, uint8_t out[3]) {
        const uint8_t r5 = static_cast<uint8_t>((c >> 11) & 0x1Fu);
        const uint8_t g6 = static_cast<uint8_t>((c >> 5) & 0x3Fu);
        const uint8_t b5 = static_cast<uint8_t>(c & 0x1Fu);
        out[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        out[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        out[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    };

    for (uint32_t by = 0; by < blocks_y; ++by) {
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            const uint8_t* blk = src + (by * blocks_x + bx) * 16u;
            // Bytes 0..7: explicit 4-bit alpha per pixel (16 nibbles)
            const uint8_t* cblk = blk + 8u;
            const uint16_t c0 = static_cast<uint16_t>(cblk[0] | (cblk[1] << 8));
            const uint16_t c1 = static_cast<uint16_t>(cblk[2] | (cblk[3] << 8));
            const uint32_t lut = static_cast<uint32_t>(cblk[4]) |
                                 (static_cast<uint32_t>(cblk[5]) << 8) |
                                 (static_cast<uint32_t>(cblk[6]) << 16) |
                                 (static_cast<uint32_t>(cblk[7]) << 24);
            uint8_t pal[4][3] = {};
            unpack_rgb565(c0, pal[0]);
            unpack_rgb565(c1, pal[1]);
            for (int ch = 0; ch < 3; ++ch) {
                pal[2][ch] = static_cast<uint8_t>((2u * pal[0][ch] + pal[1][ch]) / 3u);
                pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2u * pal[1][ch]) / 3u);
            }

            for (uint32_t py = 0; py < 4u; ++py) {
                const uint32_t y = by * 4u + py;
                if (y >= height) continue;
                const uint16_t arow = static_cast<uint16_t>(blk[py * 2u] | (blk[py * 2u + 1u] << 8));
                for (uint32_t px = 0; px < 4u; ++px) {
                    const uint32_t x = bx * 4u + px;
                    if (x >= width) continue;
                    const uint32_t idx = (lut >> ((py * 4u + px) * 2u)) & 0x3u;
                    const uint8_t a4 = static_cast<uint8_t>((arow >> (px * 4u)) & 0xFu);
                    const uint32_t di = (y * width + x) * 4u;
                    dst[di + 0u] = pal[idx][0];
                    dst[di + 1u] = pal[idx][1];
                    dst[di + 2u] = pal[idx][2];
                    dst[di + 3u] = static_cast<uint8_t>((a4 << 4) | a4);
                }
            }
        }
    }
    return true;
}

bool RsxTextureManager::DecodeDxt45ToRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height) {
    if (!src || !dst || width == 0u || height == 0u) return false;
    const uint32_t blocks_x = (width + 3u) / 4u;
    const uint32_t blocks_y = (height + 3u) / 4u;

    auto unpack_rgb565 = [](uint16_t c, uint8_t out[3]) {
        const uint8_t r5 = static_cast<uint8_t>((c >> 11) & 0x1Fu);
        const uint8_t g6 = static_cast<uint8_t>((c >> 5) & 0x3Fu);
        const uint8_t b5 = static_cast<uint8_t>(c & 0x1Fu);
        out[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        out[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        out[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    };

    for (uint32_t by = 0; by < blocks_y; ++by) {
        for (uint32_t bx = 0; bx < blocks_x; ++bx) {
            const uint8_t* blk = src + (by * blocks_x + bx) * 16u;
            // Bytes 0..7: interpolated alpha palette (a0, a1, 48-bit 3-bit index table)
            uint8_t apal[8] = {};
            apal[0] = blk[0];
            apal[1] = blk[1];
            if (apal[0] > apal[1]) {
                for (int i = 1; i <= 6; ++i) {
                    apal[i + 1] = static_cast<uint8_t>(((7 - i) * apal[0] + i * apal[1]) / 7);
                }
            } else {
                for (int i = 1; i <= 4; ++i) {
                    apal[i + 1] = static_cast<uint8_t>(((5 - i) * apal[0] + i * apal[1]) / 5);
                }
                apal[6] = 0u;
                apal[7] = 255u;
            }
            uint64_t abits = 0;
            for (int i = 0; i < 6; ++i) {
                abits |= static_cast<uint64_t>(blk[2 + i]) << (i * 8);
            }

            const uint8_t* cblk = blk + 8u;
            const uint16_t c0 = static_cast<uint16_t>(cblk[0] | (cblk[1] << 8));
            const uint16_t c1 = static_cast<uint16_t>(cblk[2] | (cblk[3] << 8));
            const uint32_t lut = static_cast<uint32_t>(cblk[4]) |
                                 (static_cast<uint32_t>(cblk[5]) << 8) |
                                 (static_cast<uint32_t>(cblk[6]) << 16) |
                                 (static_cast<uint32_t>(cblk[7]) << 24);
            uint8_t pal[4][3] = {};
            unpack_rgb565(c0, pal[0]);
            unpack_rgb565(c1, pal[1]);
            for (int ch = 0; ch < 3; ++ch) {
                pal[2][ch] = static_cast<uint8_t>((2u * pal[0][ch] + pal[1][ch]) / 3u);
                pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2u * pal[1][ch]) / 3u);
            }

            for (uint32_t py = 0; py < 4u; ++py) {
                const uint32_t y = by * 4u + py;
                if (y >= height) continue;
                for (uint32_t px = 0; px < 4u; ++px) {
                    const uint32_t x = bx * 4u + px;
                    if (x >= width) continue;
                    const uint32_t p = py * 4u + px;
                    const uint32_t cidx = (lut >> (p * 2u)) & 0x3u;
                    const uint32_t aidx = static_cast<uint32_t>((abits >> (p * 3u)) & 0x7u);
                    const uint32_t di = (y * width + x) * 4u;
                    dst[di + 0u] = pal[cidx][0];
                    dst[di + 1u] = pal[cidx][1];
                    dst[di + 2u] = pal[cidx][2];
                    dst[di + 3u] = apal[aidx];
                }
            }
        }
    }
    return true;
}

bool RsxTextureManager::DecodeToRgba8(RsxTextureFormat fmt, const uint8_t* src, uint8_t* dst,
                                      uint32_t width, uint32_t height, bool swizzled) {
    if (!src || !dst || width == 0u || height == 0u) return false;
    const uint32_t pixel_count = width * height;
    switch (fmt) {
        case RsxTextureFormat::A8R8G8B8: {
            if (swizzled) {
                if (!DeswizzleRgba8(src, dst, width, height)) return false;
                ConvertArgbToRgba8(dst, dst, pixel_count);
            } else {
                ConvertArgbToRgba8(src, dst, pixel_count);
            }
            return true;
        }
        case RsxTextureFormat::COMPRESSED_DXT1:
            return DecodeDxt1ToRgba8(src, dst, width, height);
        case RsxTextureFormat::COMPRESSED_DXT23:
            return DecodeDxt23ToRgba8(src, dst, width, height);
        case RsxTextureFormat::COMPRESSED_DXT45:
            return DecodeDxt45ToRgba8(src, dst, width, height);
        case RsxTextureFormat::R5G6B5: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint16_t p = static_cast<uint16_t>((src[i * 2u] << 8) | src[i * 2u + 1u]);
                const uint8_t r5 = static_cast<uint8_t>((p >> 11) & 0x1Fu);
                const uint8_t g6 = static_cast<uint8_t>((p >> 5) & 0x3Fu);
                const uint8_t b5 = static_cast<uint8_t>(p & 0x1Fu);
                const uint32_t o = i * 4u;
                dst[o + 0u] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
                dst[o + 1u] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
                dst[o + 2u] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
                dst[o + 3u] = 255u;
            }
            return true;
        }
        case RsxTextureFormat::B8: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint8_t v = src[i];
                const uint32_t o = i * 4u;
                dst[o + 0u] = v;
                dst[o + 1u] = v;
                dst[o + 2u] = v;
                dst[o + 3u] = 255u;
            }
            return true;
        }
        case RsxTextureFormat::G8B8:
        case RsxTextureFormat::HILO8: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint8_t g = src[i * 2u + 0u];
                const uint8_t b = src[i * 2u + 1u];
                const uint32_t o = i * 4u;
                dst[o + 0u] = 0u;
                dst[o + 1u] = g;
                dst[o + 2u] = b;
                dst[o + 3u] = 255u;
            }
            return true;
        }
        case RsxTextureFormat::A1R5G5B5:
        case RsxTextureFormat::D1R5G5B5: {
            const bool has_alpha = (fmt == RsxTextureFormat::A1R5G5B5);
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint16_t p = (uint16_t(src[i * 2u]) << 8) | uint16_t(src[i * 2u + 1u]);
                const uint32_t o = i * 4u;
                dst[o + 0u] = static_cast<uint8_t>((((p >> 10) & 0x1Fu) * 255u) / 31u);
                dst[o + 1u] = static_cast<uint8_t>((((p >> 5) & 0x1Fu) * 255u) / 31u);
                dst[o + 2u] = static_cast<uint8_t>(((p & 0x1Fu) * 255u) / 31u);
                dst[o + 3u] = has_alpha ? ((p & 0x8000u) ? 255u : 0u) : 255u;
            }
            return true;
        }
        case RsxTextureFormat::R5G5B5A1: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint16_t p = (uint16_t(src[i * 2u]) << 8) | uint16_t(src[i * 2u + 1u]);
                const uint32_t o = i * 4u;
                dst[o + 0u] = static_cast<uint8_t>((((p >> 11) & 0x1Fu) * 255u) / 31u);
                dst[o + 1u] = static_cast<uint8_t>((((p >> 6) & 0x1Fu) * 255u) / 31u);
                dst[o + 2u] = static_cast<uint8_t>((((p >> 1) & 0x1Fu) * 255u) / 31u);
                dst[o + 3u] = (p & 1u) ? 255u : 0u;
            }
            return true;
        }
        case RsxTextureFormat::A4R4G4B4: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint16_t p = (uint16_t(src[i * 2u]) << 8) | uint16_t(src[i * 2u + 1u]);
                const uint32_t o = i * 4u;
                dst[o + 0u] = static_cast<uint8_t>(((p >> 8) & 0xFu) * 17u);
                dst[o + 1u] = static_cast<uint8_t>(((p >> 4) & 0xFu) * 17u);
                dst[o + 2u] = static_cast<uint8_t>((p & 0xFu) * 17u);
                dst[o + 3u] = static_cast<uint8_t>(((p >> 12) & 0xFu) * 17u);
            }
            return true;
        }
        case RsxTextureFormat::A8B8G8R8: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint32_t o = i * 4u;
                dst[o + 0u] = src[o + 3u];
                dst[o + 1u] = src[o + 2u];
                dst[o + 2u] = src[o + 1u];
                dst[o + 3u] = src[o + 0u];
            }
            return true;
        }
        case RsxTextureFormat::D16: {
            for (uint32_t i = 0; i < pixel_count; ++i) {
                const uint8_t hi = src[i * 2u];
                const uint32_t o = i * 4u;
                dst[o + 0u] = hi;
                dst[o + 1u] = hi;
                dst[o + 2u] = hi;
                dst[o + 3u] = 255u;
            }
            return true;
        }
        default:
            return false;
    }
}

bool RsxTextureManager::GenerateMipLevelRgba8(const uint8_t* src, uint32_t src_w, uint32_t src_h,
                                              uint8_t* dst, uint32_t& dst_w, uint32_t& dst_h) {
    if (!src || !dst || src_w == 0u || src_h == 0u) return false;
    dst_w = (src_w > 1u) ? (src_w / 2u) : 1u;
    dst_h = (src_h > 1u) ? (src_h / 2u) : 1u;
    for (uint32_t y = 0; y < dst_h; ++y) {
        const uint32_t sy0 = (y * 2u < src_h) ? (y * 2u) : (src_h - 1u);
        const uint32_t sy1 = (sy0 + 1u < src_h) ? (sy0 + 1u) : sy0;
        for (uint32_t x = 0; x < dst_w; ++x) {
            const uint32_t sx0 = (x * 2u < src_w) ? (x * 2u) : (src_w - 1u);
            const uint32_t sx1 = (sx0 + 1u < src_w) ? (sx0 + 1u) : sx0;
            const uint32_t i00 = (sy0 * src_w + sx0) * 4u;
            const uint32_t i10 = (sy0 * src_w + sx1) * 4u;
            const uint32_t i01 = (sy1 * src_w + sx0) * 4u;
            const uint32_t i11 = (sy1 * src_w + sx1) * 4u;
            const uint32_t di = (y * dst_w + x) * 4u;
            for (uint32_t c = 0; c < 4u; ++c) {
                dst[di + c] = static_cast<uint8_t>(
                    (uint32_t(src[i00 + c]) + uint32_t(src[i10 + c]) +
                     uint32_t(src[i01 + c]) + uint32_t(src[i11 + c]) + 2u) / 4u);
            }
        }
    }
    return true;
}

uint32_t RsxTextureManager::ComputeCrc32(const uint8_t* data, size_t size) {
    if (!data && size > 0u) return 0u;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

bool RsxTextureManager::ParsePngHeader(const uint8_t* data, size_t size, PngHeaderInfo& out) {
    out = PngHeaderInfo{};
    // Minimum valid PNG header: 8B sig + 4B len + 4B "IHDR" + 13B payload + 4B CRC = 33 bytes
    if (!data || size < 33u) return false;
    static constexpr uint8_t kPngSig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    for (int i = 0; i < 8; ++i) {
        if (data[i] != kPngSig[i]) return false;
    }
    auto rd32 = [](const uint8_t* p) -> uint32_t {
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    };
    const uint32_t chunk_len = rd32(data + 8);
    if (chunk_len != 13u) return false;
    if (data[12] != 'I' || data[13] != 'H' || data[14] != 'D' || data[15] != 'R') return false;

    const uint32_t expected_crc = rd32(data + 29);
    const uint32_t actual_crc = ComputeCrc32(data + 12, 17u); // "IHDR" + 13B payload
    if (actual_crc != expected_crc) return false;

    const uint32_t w = rd32(data + 16);
    const uint32_t h = rd32(data + 20);
    if (w == 0u || h == 0u) return false;

    out.width = w;
    out.height = h;
    out.bit_depth = data[24];
    out.color_type = data[25];
    out.compression = data[26];
    out.filter = data[27];
    out.interlace = data[28];
    out.crc32 = actual_crc;
    return true;
}

bool RsxTextureManager::ParseJpegHeader(const uint8_t* data, size_t size, JpegHeaderInfo& out) {
    out = JpegHeaderInfo{};
    if (!data || size < 4u) return false;
    if (data[0] != 0xFFu || data[1] != 0xD8u) return false; // SOI

    size_t pos = 2u;
    while (pos < size) {
        if (data[pos] != 0xFFu) return false;
        while (pos < size && data[pos] == 0xFFu) pos++;
        if (pos >= size) return false;

        const uint8_t marker = data[pos++];
        if (marker == 0xD9u || marker == 0xDAu) return false; // EOI or SOS before SOF
        if (marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) continue; // standalone TEM/RSTn

        if (pos + 2u > size) return false;
        const uint16_t seg_len = static_cast<uint16_t>((uint16_t(data[pos]) << 8) | data[pos + 1u]);
        if (seg_len < 2u || pos + seg_len > size) return false;

        if (marker == 0xC0u || marker == 0xC2u) { // SOF0 (baseline) or SOF2 (progressive)
            if (seg_len < 8u) return false;
            const uint8_t precision = data[pos + 2u];
            const uint16_t h = static_cast<uint16_t>((uint16_t(data[pos + 3u]) << 8) | data[pos + 4u]);
            const uint16_t w = static_cast<uint16_t>((uint16_t(data[pos + 5u]) << 8) | data[pos + 6u]);
            const uint8_t comps = data[pos + 7u];
            if (w == 0u || h == 0u || comps == 0u) return false;
            out.width = w;
            out.height = h;
            out.precision = precision;
            out.components = comps;
            out.progressive = (marker == 0xC2u);
            return true;
        }
        pos += seg_len;
    }
    return false;
}

bool RsxTextureManager::RasterizeAsciiGlyphRgba8(char ch, uint8_t* dst, uint32_t dst_stride_px,
                                                 uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!dst || dst_stride_px < 8u) return false;
    uint8_t c = static_cast<uint8_t>(ch);
    if (c >= 'a' && c <= 'z') c = static_cast<uint8_t>(c - ('a' - 'A'));
    if (c < 0x20u || c > 0x5Fu) return false;

    // Compact 8x8 uppercase/digit/punctuation glyph table (64 glyphs x 8 rows, MSB = left pixel).
    static constexpr uint8_t kFont8x8[64][8] = {
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // 0x20 ' '
        {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // 0x21 '!'
        {0x6C,0x6C,0x24,0x00,0x00,0x00,0x00,0x00}, // 0x22 '"'
        {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, // 0x23 '#'
        {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, // 0x24 '$'
        {0x00,0x66,0xAC,0x18,0x30,0x6A,0xCC,0x00}, // 0x25 '%'
        {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, // 0x26 '&'
        {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, // 0x27 '''
        {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, // 0x28 '('
        {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, // 0x29 ')'
        {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // 0x2A '*'
        {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, // 0x2B '+'
        {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, // 0x2C ','
        {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, // 0x2D '-'
        {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, // 0x2E '.'
        {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00}, // 0x2F '/'
        {0x3C,0x66,0x6E,0x76,0x66,0x66,0x3C,0x00}, // 0x30 '0'
        {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, // 0x31 '1'
        {0x3C,0x66,0x06,0x1C,0x30,0x66,0x7E,0x00}, // 0x32 '2'
        {0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00}, // 0x33 '3'
        {0x0C,0x1C,0x3C,0x6C,0x7E,0x0C,0x1E,0x00}, // 0x34 '4'
        {0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00}, // 0x35 '5'
        {0x1C,0x30,0x60,0x7C,0x66,0x66,0x3C,0x00}, // 0x36 '6'
        {0x7E,0x66,0x06,0x0C,0x18,0x18,0x18,0x00}, // 0x37 '7'
        {0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00}, // 0x38 '8'
        {0x3C,0x66,0x66,0x3E,0x06,0x0C,0x38,0x00}, // 0x39 '9'
        {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, // 0x3A ':'
        {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30}, // 0x3B ';'
        {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, // 0x3C '<'
        {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, // 0x3D '='
        {0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, // 0x3E '>'
        {0x3C,0x66,0x06,0x0C,0x18,0x00,0x18,0x00}, // 0x3F '?'
        {0x3C,0x66,0x6E,0x6E,0x60,0x62,0x3C,0x00}, // 0x40 '@'
        {0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00}, // 0x41 'A'
        {0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00}, // 0x42 'B'
        {0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00}, // 0x43 'C'
        {0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00}, // 0x44 'D'
        {0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00}, // 0x45 'E'
        {0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00}, // 0x46 'F'
        {0x3C,0x66,0x60,0x6E,0x66,0x66,0x3E,0x00}, // 0x47 'G'
        {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}, // 0x48 'H'
        {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 0x49 'I'
        {0x1E,0x0C,0x0C,0x0C,0x6C,0x6C,0x38,0x00}, // 0x4A 'J'
        {0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00}, // 0x4B 'K'
        {0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00}, // 0x4C 'L'
        {0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x00}, // 0x4D 'M'
        {0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00}, // 0x4E 'N'
        {0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, // 0x4F 'O'
        {0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}, // 0x50 'P'
        {0x3C,0x66,0x66,0x66,0x6E,0x3C,0x06,0x00}, // 0x51 'Q'
        {0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}, // 0x52 'R'
        {0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00}, // 0x53 'S'
        {0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, // 0x54 'T'
        {0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, // 0x55 'U'
        {0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00}, // 0x56 'V'
        {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // 0x57 'W'
        {0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00}, // 0x58 'X'
        {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}, // 0x59 'Y'
        {0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00}, // 0x5A 'Z'
        {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, // 0x5B '['
        {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00}, // 0x5C '\'
        {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, // 0x5D ']'
        {0x18,0x3C,0x66,0x00,0x00,0x00,0x00,0x00}, // 0x5E '^'
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // 0x5F '_'
    };

    const uint8_t* rows = kFont8x8[c - 0x20u];
    for (uint32_t y = 0; y < 8u; ++y) {
        const uint8_t bits = rows[y];
        for (uint32_t x = 0; x < 8u; ++x) {
            if ((bits & (0x80u >> x)) != 0u) {
                const uint32_t off = (y * dst_stride_px + x) * 4u;
                dst[off + 0u] = r;
                dst[off + 1u] = g;
                dst[off + 2u] = b;
                dst[off + 3u] = a;
            }
        }
    }
    return true;
}

uint32_t RsxTextureManager::RasterizeAsciiStringRgba8(const char* text, uint8_t* fb, uint32_t fb_w, uint32_t fb_h,
                                                    uint32_t origin_x, uint32_t origin_y,
                                                    uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!text || !fb || fb_w < 8u || fb_h < 8u) return 0u;
    uint32_t cx = origin_x;
    uint32_t cy = origin_y;
    uint32_t drawn = 0u;
    for (const char* p = text; *p != '\0'; ++p) {
        if (*p == '\n') {
            cx = origin_x;
            cy += 9u;
            if (cy + 8u > fb_h) break;
            continue;
        }
        if (cy + 8u > fb_h) break;
        if (cx + 8u <= fb_w) {
            uint8_t* cell = fb + (cy * fb_w + cx) * 4u;
            if (RasterizeAsciiGlyphRgba8(*p, cell, fb_w, r, g, b, a)) {
                drawn++;
            }
        }
        cx += 8u;
    }
    return drawn;
}

bool RsxTextureManager::ParseBmpHeader(const uint8_t* data, size_t size, BmpHeaderInfo& out) {
    out = BmpHeaderInfo{};
    // Minimum BMP header: 14B BITMAPFILEHEADER + 40B BITMAPINFOHEADER = 54 bytes
    if (!data || size < 54u) return false;
    if (data[0] != 'B' || data[1] != 'M') return false;

    auto rd16 = [](const uint8_t* p) -> uint16_t {
        return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
    };
    auto rd32 = [](const uint8_t* p) -> uint32_t {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    };

    const uint32_t data_offset = rd32(data + 10);
    const uint32_t dib_size = rd32(data + 14);
    if (dib_size < 40u || data_offset < 54u || data_offset > size) return false;

    const int32_t raw_w = static_cast<int32_t>(rd32(data + 18));
    const int32_t raw_h = static_cast<int32_t>(rd32(data + 22));
    const uint16_t planes = rd16(data + 26);
    const uint16_t bpp = rd16(data + 28);
    const uint32_t compression = rd32(data + 30);

    if (planes != 1u || compression != 0u) return false; // BI_RGB only
    if (bpp != 24u && bpp != 32u) return false;
    if (raw_w <= 0 || raw_h == 0 || raw_h == INT32_MIN) return false;

    out.width = static_cast<uint32_t>(raw_w);
    out.top_down = (raw_h < 0);
    out.height = static_cast<uint32_t>(out.top_down ? -raw_h : raw_h);
    out.bpp = bpp;
    out.data_offset = data_offset;
    return true;
}

bool RsxTextureManager::DecodeBmpToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                         size_t dst_size, BmpHeaderInfo& out_info) {
    if (!dst || !ParseBmpHeader(data, size, out_info)) return false;

    const uint64_t w = out_info.width;
    const uint64_t h = out_info.height;
    const uint64_t needed_dst = w * h * 4u;
    if (needed_dst == 0u || needed_dst > dst_size) return false;

    const uint64_t bytes_per_px = (out_info.bpp == 32u) ? 4u : 3u;
    const uint64_t src_stride = ((w * bytes_per_px) + 3u) & ~uint64_t(3u);
    const uint64_t src_end = uint64_t(out_info.data_offset) + src_stride * h;
    if (src_end > size) return false;

    for (uint32_t y = 0; y < out_info.height; ++y) {
        const uint32_t src_row_idx = out_info.top_down ? y : (out_info.height - 1u - y);
        const uint8_t* src_row = data + out_info.data_offset + uint64_t(src_row_idx) * src_stride;
        uint8_t* dst_row = dst + uint64_t(y) * w * 4u;
        for (uint32_t x = 0; x < out_info.width; ++x) {
            const uint8_t* sp = src_row + x * bytes_per_px;
            uint8_t* dp = dst_row + x * 4u;
            dp[0] = sp[2]; // R
            dp[1] = sp[1]; // G
            dp[2] = sp[0]; // B
            dp[3] = (out_info.bpp == 32u) ? sp[3] : 255u; // A
        }
    }
    return true;
}

bool RsxTextureManager::ParseTgaHeader(const uint8_t* data, size_t size, TgaHeaderInfo& out) {
    out = TgaHeaderInfo{};
    if (!data || size < 18u) return false;
    const uint8_t id_len = data[0];
    const uint8_t color_map_type = data[1];
    const uint8_t image_type = data[2];
    if (color_map_type != 0u || image_type != 2u) return false; // uncompressed true-color only

    const uint16_t w = static_cast<uint16_t>(uint16_t(data[12]) | (uint16_t(data[13]) << 8));
    const uint16_t h = static_cast<uint16_t>(uint16_t(data[14]) | (uint16_t(data[15]) << 8));
    const uint8_t bpp = data[16];
    const uint8_t desc = data[17];
    if (w == 0u || h == 0u) return false;
    if (bpp != 24u && bpp != 32u) return false;

    const size_t data_off = 18u + static_cast<size_t>(id_len);
    if (data_off > size) return false;

    out.width = w;
    out.height = h;
    out.bpp = bpp;
    out.data_offset = static_cast<uint32_t>(data_off);
    out.top_down = (desc & 0x20u) != 0u;
    return true;
}

bool RsxTextureManager::DecodeTgaToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                         size_t dst_size, TgaHeaderInfo& out_info) {
    if (!dst || !ParseTgaHeader(data, size, out_info)) return false;

    const uint64_t w = out_info.width;
    const uint64_t h = out_info.height;
    const uint64_t needed_dst = w * h * 4u;
    if (needed_dst == 0u || needed_dst > dst_size) return false;

    const uint64_t bytes_per_px = (out_info.bpp == 32u) ? 4u : 3u;
    const uint64_t src_end = uint64_t(out_info.data_offset) + w * h * bytes_per_px;
    if (src_end > size) return false;

    for (uint32_t y = 0; y < out_info.height; ++y) {
        const uint32_t src_row_idx = out_info.top_down ? y : (out_info.height - 1u - y);
        const uint8_t* src_row = data + out_info.data_offset + uint64_t(src_row_idx) * w * bytes_per_px;
        uint8_t* dst_row = dst + uint64_t(y) * w * 4u;
        for (uint32_t x = 0; x < out_info.width; ++x) {
            const uint8_t* sp = src_row + x * bytes_per_px;
            uint8_t* dp = dst_row + x * 4u;
            dp[0] = sp[2]; // R
            dp[1] = sp[1]; // G
            dp[2] = sp[0]; // B
            dp[3] = (out_info.bpp == 32u) ? sp[3] : 255u; // A
        }
    }
    return true;
}

bool RsxTextureManager::ParseDdsHeader(const uint8_t* data, size_t size, DdsHeaderInfo& out) {
    out = DdsHeaderInfo{};
    // Minimum DDS header: 4B "DDS " magic + 124B DDS_HEADER = 128 bytes
    if (!data || size < 128u) return false;
    if (data[0] != 'D' || data[1] != 'D' || data[2] != 'S' || data[3] != ' ') return false;

    auto rd32 = [](const uint8_t* p) -> uint32_t {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    };

    const uint32_t dw_size = rd32(data + 4);
    if (dw_size != 124u) return false;

    const uint32_t h = rd32(data + 12);
    const uint32_t w = rd32(data + 16);
    const uint32_t mips = rd32(data + 28);
    if (w == 0u || h == 0u) return false;

    // DDS_PIXELFORMAT starts at offset 76 (size 32 bytes)
    const uint32_t pf_flags = rd32(data + 80);
    const uint32_t pf_fourcc = rd32(data + 84);
    const uint32_t pf_rgb_bits = rd32(data + 88);

    constexpr uint32_t kDdpfFourcc = 0x4u;
    constexpr uint32_t kDdpfRgb = 0x40u;
    constexpr uint32_t kFourccDxt1 = 0x31545844u; // "DXT1"
    constexpr uint32_t kFourccDxt2 = 0x32545844u; // "DXT2"
    constexpr uint32_t kFourccDxt3 = 0x33545844u; // "DXT3"
    constexpr uint32_t kFourccDxt4 = 0x34545844u; // "DXT4"
    constexpr uint32_t kFourccDxt5 = 0x35545844u; // "DXT5"

    RsxTextureFormat fmt = RsxTextureFormat::A8R8G8B8;
    if ((pf_flags & kDdpfFourcc) != 0u) {
        if (pf_fourcc == kFourccDxt1) fmt = RsxTextureFormat::COMPRESSED_DXT1;
        else if (pf_fourcc == kFourccDxt2 || pf_fourcc == kFourccDxt3) fmt = RsxTextureFormat::COMPRESSED_DXT23;
        else if (pf_fourcc == kFourccDxt4 || pf_fourcc == kFourccDxt5) fmt = RsxTextureFormat::COMPRESSED_DXT45;
        else return false;
    } else if ((pf_flags & kDdpfRgb) != 0u && pf_rgb_bits == 32u) {
        fmt = RsxTextureFormat::A8R8G8B8;
    } else {
        return false;
    }

    out.width = w;
    out.height = h;
    out.mipmaps = (mips > 0u) ? mips : 1u;
    out.format = fmt;
    out.data_offset = 128u;
    return true;
}

bool RsxTextureManager::DecodeDdsBaseToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                             size_t dst_size, DdsHeaderInfo& out_info) {
    if (!dst || !ParseDdsHeader(data, size, out_info)) return false;

    const uint64_t w = out_info.width;
    const uint64_t h = out_info.height;
    const uint64_t needed_dst = w * h * 4u;
    if (needed_dst == 0u || needed_dst > dst_size) return false;

    const uint8_t* payload = data + out_info.data_offset;
    const size_t avail = size - out_info.data_offset;
    const uint64_t bx = (w + 3u) / 4u;
    const uint64_t by = (h + 3u) / 4u;

    switch (out_info.format) {
        case RsxTextureFormat::COMPRESSED_DXT1:
            if (avail < bx * by * 8u) return false;
            return DecodeDxt1ToRgba8(payload, dst, out_info.width, out_info.height);
        case RsxTextureFormat::COMPRESSED_DXT23:
            if (avail < bx * by * 16u) return false;
            return DecodeDxt23ToRgba8(payload, dst, out_info.width, out_info.height);
        case RsxTextureFormat::COMPRESSED_DXT45:
            if (avail < bx * by * 16u) return false;
            return DecodeDxt45ToRgba8(payload, dst, out_info.width, out_info.height);
        case RsxTextureFormat::A8R8G8B8:
            if (avail < needed_dst) return false;
            ConvertArgbToRgba8(payload, dst, static_cast<uint32_t>(w * h));
            return true;
        default:
            return false;
    }
}

RsxTextureManager::ImageContainer RsxTextureManager::DetectImageContainer(const uint8_t* data, size_t size) {
    if (!data || size < 4u) return ImageContainer::Unknown;
    if (size >= 8u &&
        data[0] == 0x89u && data[1] == 'P' && data[2] == 'N' && data[3] == 'G' &&
        data[4] == 0x0Du && data[5] == 0x0Au && data[6] == 0x1Au && data[7] == 0x0Au) {
        return ImageContainer::Png;
    }
    if (data[0] == 0xFFu && data[1] == 0xD8u) {
        return ImageContainer::Jpeg;
    }
    if (data[0] == 'B' && data[1] == 'M') {
        return ImageContainer::Bmp;
    }
    if (data[0] == 'D' && data[1] == 'D' && data[2] == 'S' && data[3] == ' ') {
        return ImageContainer::Dds;
    }
    TgaHeaderInfo tga;
    if (ParseTgaHeader(data, size, tga)) {
        return ImageContainer::Tga;
    }
    return ImageContainer::Unknown;
}

bool RsxTextureManager::DecodeContainerToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                               size_t dst_size, uint32_t& out_w, uint32_t& out_h,
                                               ImageContainer& out_container) {
    out_w = 0u;
    out_h = 0u;
    out_container = DetectImageContainer(data, size);
    switch (out_container) {
        case ImageContainer::Bmp: {
            BmpHeaderInfo info;
            if (!DecodeBmpToRgba8(data, size, dst, dst_size, info)) return false;
            out_w = info.width;
            out_h = info.height;
            return true;
        }
        case ImageContainer::Tga: {
            TgaHeaderInfo info;
            if (!DecodeTgaToRgba8(data, size, dst, dst_size, info)) return false;
            out_w = info.width;
            out_h = info.height;
            return true;
        }
        case ImageContainer::Dds: {
            DdsHeaderInfo info;
            if (!DecodeDdsBaseToRgba8(data, size, dst, dst_size, info)) return false;
            out_w = info.width;
            out_h = info.height;
            return true;
        }
        default:
            return false;
    }
}

} // namespace rpcs3_wasm::rsx
