#include "graphics/rsx_webgpu/rsx_framebuffer.h"

#include <algorithm>

namespace rpcs3_wasm::rsx {

void RsxFramebuffer::SetTarget(const WebGpuRenderTargetDesc& desc) {
    state_.target = desc;
    state_.dirty = true;
}

void RsxFramebuffer::SetViewport(const RsxRect& vp) {
    state_.viewport = vp;
    state_.dirty = true;
}

void RsxFramebuffer::SetScissor(const RsxRect& sc) {
    state_.scissor = sc;
    state_.dirty = true;
}

void RsxFramebuffer::SetClearState(const RsxClearState& clear) {
    state_.clear = clear;
    state_.dirty = true;
}

RsxRect RsxFramebuffer::ClampedScissor() const {
    RsxRect r = state_.scissor;
    const uint32_t max_w = state_.target.width;
    const uint32_t max_h = state_.target.height;
    r.x = static_cast<uint16_t>(std::min<uint32_t>(r.x, max_w));
    r.y = static_cast<uint16_t>(std::min<uint32_t>(r.y, max_h));
    r.width = static_cast<uint16_t>(std::min<uint32_t>(r.width, max_w - r.x));
    r.height = static_cast<uint16_t>(std::min<uint32_t>(r.height, max_h - r.y));
    return r;
}

} // namespace rpcs3_wasm::rsx
