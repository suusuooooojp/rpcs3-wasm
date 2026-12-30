#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace rpcs3_wasm::rsx {

enum class RsxTextureFormat : uint32_t {
    B8 = 0x81,
    A1R5G5B5 = 0x82,
    A4R4G4B4 = 0x83,
    R5G6B5 = 0x84,
    A8R8G8B8 = 0x85,
    COMPRESSED_DXT1 = 0x86,
    COMPRESSED_DXT23 = 0x87,
    COMPRESSED_DXT45 = 0x88,
    G8B8 = 0x8B,
    D16 = 0x90,
    W32_Z32_Y32_X32_FLOAT = 0x94,
    W16_Z16_Y16_X16_FLOAT = 0x95,
    D1R5G5B5 = 0x96,
    R5G5B5A1 = 0x97,
    A8B8G8R8 = 0x98,
    D24S8 = 0x9A,
    HILO8 = 0x9B,
    X32_FLOAT = 0x9C
};

struct RsxTextureEntry {
    uint32_t offset = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipmaps = 1;
    RsxTextureFormat format = RsxTextureFormat::A8R8G8B8;
    std::string webgpu_format;
    uint64_t estimated_bytes = 0;
    uint64_t last_used_frame = 0;
    bool uploaded = false;
    bool needs_cpu_decode = false;
};

class RsxTextureManager {
public:
    RsxTextureManager();
    ~RsxTextureManager();

    // Registers texture metadata lazily; GPU upload happens on first draw bind.
    bool RegisterTexture(uint32_t offset, uint32_t width, uint32_t height,
                         uint32_t mipmaps, RsxTextureFormat format, uint64_t frame);
    bool EnsureUploaded(uint32_t offset, uint64_t frame, bool supports_bc_textures);
    const RsxTextureEntry* Find(uint32_t offset) const;

    uint64_t EvictLRU(uint64_t bytes_needed);
    void Clear();

    uint64_t UploadedBytes() const { return uploaded_bytes_; }
    size_t EntryCount() const { return entries_.size(); }

    // PS3 RSX Morton Z-order swizzle decode & A8R8G8B8 -> R8G8B8A8 conversion helpers.
    static bool DeswizzleRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height);
    static void ConvertArgbToRgba8(const uint8_t* src, uint8_t* dst, uint32_t pixel_count);
    static bool DecodeDxt1ToRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height);
    static bool DecodeDxt23ToRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height);
    static bool DecodeDxt45ToRgba8(const uint8_t* src, uint8_t* dst, uint32_t width, uint32_t height);
    static bool DecodeToRgba8(RsxTextureFormat fmt, const uint8_t* src, uint8_t* dst,
                              uint32_t width, uint32_t height, bool swizzled = false);
    static bool GenerateMipLevelRgba8(const uint8_t* src, uint32_t src_w, uint32_t src_h,
                                      uint8_t* dst, uint32_t& dst_w, uint32_t& dst_h);

    struct PngHeaderInfo {
        uint32_t width = 0;
        uint32_t height = 0;
        uint8_t bit_depth = 0;
        uint8_t color_type = 0;
        uint8_t compression = 0;
        uint8_t filter = 0;
        uint8_t interlace = 0;
        uint32_t crc32 = 0;
    };
    static uint32_t ComputeCrc32(const uint8_t* data, size_t size);
    static bool ParsePngHeader(const uint8_t* data, size_t size, PngHeaderInfo& out);

    struct JpegHeaderInfo {
        uint32_t width = 0;
        uint32_t height = 0;
        uint8_t precision = 0;
        uint8_t components = 0;
        bool progressive = false;
    };
    static bool ParseJpegHeader(const uint8_t* data, size_t size, JpegHeaderInfo& out);
    static bool RasterizeAsciiGlyphRgba8(char ch, uint8_t* dst, uint32_t dst_stride_px,
                                         uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    static uint32_t RasterizeAsciiStringRgba8(const char* text, uint8_t* fb, uint32_t fb_w, uint32_t fb_h,
                                              uint32_t origin_x, uint32_t origin_y,
                                              uint8_t r, uint8_t g, uint8_t b, uint8_t a);

    struct BmpHeaderInfo {
        uint32_t width = 0;
        uint32_t height = 0;
        uint16_t bpp = 0;
        uint32_t data_offset = 0;
        bool top_down = false;
    };
    static bool ParseBmpHeader(const uint8_t* data, size_t size, BmpHeaderInfo& out);
    static bool DecodeBmpToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                 size_t dst_size, BmpHeaderInfo& out_info);

    struct TgaHeaderInfo {
        uint32_t width = 0;
        uint32_t height = 0;
        uint8_t bpp = 0;
        uint32_t data_offset = 0;
        bool top_down = false;
    };
    static bool ParseTgaHeader(const uint8_t* data, size_t size, TgaHeaderInfo& out);
    static bool DecodeTgaToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                 size_t dst_size, TgaHeaderInfo& out_info);

    struct DdsHeaderInfo {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mipmaps = 1;
        RsxTextureFormat format = RsxTextureFormat::A8R8G8B8;
        uint32_t data_offset = 128u;
    };
    static bool ParseDdsHeader(const uint8_t* data, size_t size, DdsHeaderInfo& out);
    static bool DecodeDdsBaseToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                     size_t dst_size, DdsHeaderInfo& out_info);

    enum class ImageContainer : uint8_t {
        Unknown = 0,
        Png = 1,
        Jpeg = 2,
        Bmp = 3,
        Tga = 4,
        Dds = 5,
    };
    static ImageContainer DetectImageContainer(const uint8_t* data, size_t size);
    static bool DecodeContainerToRgba8(const uint8_t* data, size_t size, uint8_t* dst,
                                       size_t dst_size, uint32_t& out_w, uint32_t& out_h,
                                       ImageContainer& out_container);

private:
    uint64_t EstimateBytes(uint32_t w, uint32_t h, uint32_t mips, RsxTextureFormat fmt) const;

    uint64_t uploaded_bytes_ = 0;
    std::unordered_map<uint32_t, RsxTextureEntry> entries_;
};

} // namespace rpcs3_wasm::rsx
