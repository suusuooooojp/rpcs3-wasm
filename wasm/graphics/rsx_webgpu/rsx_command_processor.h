#pragma once

#include "graphics/rsx_webgpu/rsx_types.h"

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm::rsx {

class RsxCommandProcessor {
public:
    using DrawCallback = std::function<void(const RsxDrawCall&)>;
    using ClearCallback = std::function<void(const RsxClearState&)>;
    using SemaphoreCallback = std::function<void(uint32_t offset, uint32_t value)>;
    using ReportCallback = std::function<void(uint32_t offset, uint32_t report_type)>;

    void SetDrawCallback(DrawCallback cb) { on_draw_ = std::move(cb); }
    void SetClearCallback(ClearCallback cb) { on_clear_ = std::move(cb); }
    void SetSemaphoreCallback(SemaphoreCallback cb) { on_semaphore_ = std::move(cb); }
    void SetReportCallback(ReportCallback cb) { on_report_ = std::move(cb); }

    void Reset();
    void ProcessMethod(uint32_t method, uint32_t arg);
    uint32_t ProcessCommandBuffer(const uint32_t* words, size_t count);

    uint32_t ReadRegister(uint32_t reg) const;
    const RsxRect& Viewport() const { return viewport_; }
    const RsxRect& Scissor() const { return scissor_; }
    const RsxClearState& ClearState() const { return clear_state_; }
    RsxPrimitive ActivePrimitive() const { return active_primitive_; }
    uint64_t CommandsProcessed() const { return commands_processed_; }
    uint64_t DrawsIssued() const { return draws_issued_; }
    const std::vector<uint32_t>& UnhandledMethods() const { return unhandled_methods_; }

private:
    std::unordered_map<uint32_t, uint32_t> regs_;
    std::vector<uint32_t> unhandled_methods_;
    RsxRect viewport_;
    RsxRect scissor_;
    RsxClearState clear_state_;
    RsxPrimitive active_primitive_ = RsxPrimitive::Triangles;
    uint32_t semaphore_offset_ = 0;
    uint64_t commands_processed_ = 0;
    uint64_t draws_issued_ = 0;

    DrawCallback on_draw_;
    ClearCallback on_clear_;
    SemaphoreCallback on_semaphore_;
    ReportCallback on_report_;
};

} // namespace rpcs3_wasm::rsx
