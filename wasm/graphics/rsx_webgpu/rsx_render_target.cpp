#include "graphics/rsx_webgpu/rsx_render_target.h"

namespace rpcs3_wasm::rsx {

const char* RsxRenderTargetManager::MapColorFormatToWebGpu(RsxSurfaceColorFormat fmt, bool& needs_conversion) {
    needs_conversion = false;
    switch (fmt) {
        case RsxSurfaceColorFormat::A8R8G8B8:
        case RsxSurfaceColorFormat::X8R8G8B8_Z8R8G8B8:
        case RsxSurfaceColorFormat::X8R8G8B8_O8R8G8B8:
            return "bgra8unorm";
        case RsxSurfaceColorFormat::A8B8G8R8:
        case RsxSurfaceColorFormat::X8B8G8R8_Z8B8G8R8:
        case RsxSurfaceColorFormat::X8B8G8R8_O8B8G8R8:
            return "rgba8unorm";
        case RsxSurfaceColorFormat::F_W16Z16Y16X16:
            return "rgba16float";
        case RsxSurfaceColorFormat::F_W32Z32Y32X32:
            return "rgba32float";
        case RsxSurfaceColorFormat::F_X32:
            return "r32float";
        case RsxSurfaceColorFormat::B8:
            return "r8unorm";
        case RsxSurfaceColorFormat::G8B8:
            return "rg8unorm";
        case RsxSurfaceColorFormat::R5G6B5:
        case RsxSurfaceColorFormat::X1R5G5B5_Z1R5G5B5:
        case RsxSurfaceColorFormat::X1R5G5B5_O1R5G5B5:
            needs_conversion = true;
            return "rgba8unorm"; // Explicit conversion fallback required
        default:
            needs_conversion = true;
            return "rgba8unorm";
    }
}

const char* RsxRenderTargetManager::MapDepthFormatToWebGpu(RsxSurfaceDepthFormat fmt, bool& needs_conversion) {
    needs_conversion = false;
    switch (fmt) {
        case RsxSurfaceDepthFormat::Z16:
            return "depth16unorm";
        case RsxSurfaceDepthFormat::Z24S8:
            return "depth24plus-stencil8";
        default:
            needs_conversion = true;
            return "depth24plus-stencil8";
    }
}

WebGpuRenderTargetDesc RsxRenderTargetManager::Resolve(
    RsxSurfaceColorFormat color_fmt,
    RsxSurfaceDepthFormat depth_fmt,
    uint32_t width,
    uint32_t height,
    uint32_t color_offset,
    uint32_t zeta_offset,
    uint32_t requested_msaa) const {
    WebGpuRenderTargetDesc desc;
    desc.color_offset = color_offset;
    desc.zeta_offset = zeta_offset;
    desc.width = width > 0 ? width : 1280;
    desc.height = height > 0 ? height : 720;

    // WebGPU guarantees sample counts of 1 or 4 for multisampled render targets.
    if (requested_msaa == 4) {
        desc.sample_count = 4;
    } else if (requested_msaa > 1) {
        desc.sample_count = 1;
        desc.diagnostic = "Requested MSAA sample count unsupported by WebGPU; clamped to 1";
    }

    bool color_conv = false;
    bool depth_conv = false;
    desc.color_format = MapColorFormatToWebGpu(color_fmt, color_conv);
    desc.depth_format = MapDepthFormatToWebGpu(depth_fmt, depth_conv);
    desc.requires_software_conversion = color_conv || depth_conv;
    if (color_conv) {
        desc.diagnostic += "16-bit/unknown RSX color surface requires CPU/shader RGBA8 conversion. ";
    }
    return desc;
}

} // namespace rpcs3_wasm::rsx
