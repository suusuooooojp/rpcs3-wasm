#pragma once

#include "graphics/rsx_webgpu/rsx_render_target.h"
#include "graphics/rsx_webgpu/rsx_types.h"

namespace rpcs3_wasm::rsx {

struct FramebufferState {
    WebGpuRenderTargetDesc target;
    RsxClearState clear;
    RsxRect viewport;
    RsxRect scissor;
    bool dirty = true;
};

class RsxFramebuffer {
public:
    void SetTarget(const WebGpuRenderTargetDesc& desc);
    void SetViewport(const RsxRect& vp);
    void SetScissor(const RsxRect& sc);
    void SetClearState(const RsxClearState& clear);
    void MarkClean() { state_.dirty = false; }

    const FramebufferState& State() const { return state_; }
    RsxRect ClampedScissor() const;

private:
    FramebufferState state_;
};

} // namespace rpcs3_wasm::rsx
