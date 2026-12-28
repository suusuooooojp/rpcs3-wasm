#include "graphics/rsx_webgpu/rsx_webgpu.h"

namespace rpcs3_wasm::rsx {

RsxWebGpuBackend::RsxWebGpuBackend() {
    cmd_.SetDrawCallback([this](const RsxDrawCall& dc) {
        recorded_draws_.push_back(dc);

        PipelineKey key;
        key.vp_hash = dc.vp_hash ? dc.vp_hash : 0x50533356u;
        key.fp_hash = dc.fp_hash ? dc.fp_hash : 0x50533346u;
        key.primitive = static_cast<uint32_t>(dc.primitive);
        key.depth_test = dc.depth_test;
        key.depth_write = dc.depth_write;
        key.blend_enable = dc.blend_enable;

        const uint64_t h = key.ComputeHash();
        if (!pipelines_.Lookup(h, frame_index_)) {
            auto vs = shaders_.GetDefaultVertexShader();
            auto fs = shaders_.GetDefaultFragmentShader();
            PipelineCacheEntry entry;
            entry.key_hash = h;
            entry.vertex_wgsl = vs.wgsl;
            entry.fragment_wgsl = fs.wgsl;
            entry.last_used_frame = frame_index_;
            pipelines_.Insert(entry);
        }
    });

    cmd_.SetClearCallback([this](const RsxClearState& cs) {
        framebuffer_.SetClearState(cs);
    });

    cmd_.SetSemaphoreCallback([this](uint32_t offset, uint32_t val) {
        sync_.WriteSemaphore(offset, val);
    });

    cmd_.SetReportCallback([this](uint32_t offset, uint32_t report_type) {
        queries_.WriteReport(offset, static_cast<RsxQueryType>(report_type), 0);
    });
}

void RsxWebGpuBackend::Initialize(const RsxCapabilityReport& caps) {
    caps_ = caps;
    queries_.SetTimestampQuerySupported(caps.supports_timestamp_query);
    if (!caps.webgpu_available) {
        caps_.unsupported_features.push_back("WebGPU unavailable in host environment; software command recording only.");
    }
    if (!caps.supports_bc_textures) {
        caps_.warnings.push_back("BC/DXT texture compression unavailable; CPU RGBA8 decode fallback active.");
    }
    if (!caps.supports_timestamp_query) {
        caps_.warnings.push_back("WebGPU timestamp-query unavailable; RSX timestamp reports are emulated.");
    }
    framebuffer_.SetTarget(render_targets_.Resolve(
        RsxSurfaceColorFormat::A8R8G8B8,
        RsxSurfaceDepthFormat::Z24S8,
        1280, 720, 0, 0, 1));
}

void RsxWebGpuBackend::Reset() {
    cmd_.Reset();
    shaders_.ClearCache();
    pipelines_.Clear();
    textures_.Clear();
    buffers_.Clear();
    sync_.Reset();
    queries_.Reset();
    recorded_draws_.clear();
    frame_index_ = 0;
}

uint32_t RsxWebGpuBackend::SubmitCommands(const uint32_t* words, size_t count) {
    return cmd_.ProcessCommandBuffer(words, count);
}

uint64_t RsxWebGpuBackend::EndFrame() {
    frame_index_++;
    const uint64_t fence = sync_.SignalFence();
    sync_.MarkFenceCompleted(fence);
    return fence;
}

} // namespace rpcs3_wasm::rsx
