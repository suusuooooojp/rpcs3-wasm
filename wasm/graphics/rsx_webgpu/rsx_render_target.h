#pragma once

#include "graphics/rsx_webgpu/rsx_types.h"

#include <cstdint>
#include <string>

namespace rpcs3_wasm::rsx {

struct WebGpuRenderTargetDesc {
    uint32_t color_offset = 0;
    uint32_t zeta_offset = 0;
    uint32_t width = 1280;
    uint32_t height = 720;
    uint32_t sample_count = 1;
    std::string color_format = "rgba8unorm";
    std::string depth_format = "depth24plus-stencil8";
    bool requires_software_conversion = false;
    std::string diagnostic;
};

class RsxRenderTargetManager {
public:
    WebGpuRenderTargetDesc Resolve(
        RsxSurfaceColorFormat color_fmt,
        RsxSurfaceDepthFormat depth_fmt,
        uint32_t width,
        uint32_t height,
        uint32_t color_offset,
        uint32_t zeta_offset,
        uint32_t requested_msaa) const;

    static const char* MapColorFormatToWebGpu(RsxSurfaceColorFormat fmt, bool& needs_conversion);
    static const char* MapDepthFormatToWebGpu(RsxSurfaceDepthFormat fmt, bool& needs_conversion);
};

} // namespace rpcs3_wasm::rsx
