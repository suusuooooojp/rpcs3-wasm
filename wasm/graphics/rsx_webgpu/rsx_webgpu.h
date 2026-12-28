#pragma once

#include "graphics/rsx_webgpu/rsx_buffer_manager.h"
#include "graphics/rsx_webgpu/rsx_command_processor.h"
#include "graphics/rsx_webgpu/rsx_framebuffer.h"
#include "graphics/rsx_webgpu/rsx_pipeline_cache.h"
#include "graphics/rsx_webgpu/rsx_query.h"
#include "graphics/rsx_webgpu/rsx_render_target.h"
#include "graphics/rsx_webgpu/rsx_shader_translator.h"
#include "graphics/rsx_webgpu/rsx_sync.h"
#include "graphics/rsx_webgpu/rsx_texture_manager.h"
#include "graphics/rsx_webgpu/rsx_types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rpcs3_wasm::rsx {

class RsxWebGpuBackend {
public:
    RsxWebGpuBackend();

    void Initialize(const RsxCapabilityReport& caps);
    void Reset();

    // Process a raw NV4097 FIFO command stream.
    uint32_t SubmitCommands(const uint32_t* words, size_t count);

    // Advance frame counter and signal synchronization fence.
    uint64_t EndFrame();

    const RsxCapabilityReport& Capabilities() const { return caps_; }
    RsxCommandProcessor& Commands() { return cmd_; }
    RsxShaderTranslator& Shaders() { return shaders_; }
    RsxPipelineCache& Pipelines() { return pipelines_; }
    RsxTextureManager& Textures() { return textures_; }
    RsxBufferManager& Buffers() { return buffers_; }
    RsxFramebuffer& Framebuffer() { return framebuffer_; }
    RsxSyncManager& Sync() { return sync_; }
    RsxRenderTargetManager& RenderTargets() { return render_targets_; }
    RsxQueryManager& Queries() { return queries_; }

    uint64_t FrameIndex() const { return frame_index_; }
    const std::vector<RsxDrawCall>& RecordedDraws() const { return recorded_draws_; }
    void ClearRecordedDraws() { recorded_draws_.clear(); }

private:
    RsxCapabilityReport caps_;
    RsxCommandProcessor cmd_;
    RsxShaderTranslator shaders_;
    RsxPipelineCache pipelines_;
    RsxTextureManager textures_;
    RsxBufferManager buffers_;
    RsxFramebuffer framebuffer_;
    RsxSyncManager sync_;
    RsxRenderTargetManager render_targets_;
    RsxQueryManager queries_;

    uint64_t frame_index_ = 0;
    std::vector<RsxDrawCall> recorded_draws_;
};

} // namespace rpcs3_wasm::rsx
