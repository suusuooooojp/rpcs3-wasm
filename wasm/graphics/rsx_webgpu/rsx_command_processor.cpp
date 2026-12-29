#include "graphics/rsx_webgpu/rsx_command_processor.h"

namespace rpcs3_wasm::rsx {

void RsxCommandProcessor::Reset() {
    regs_.clear();
    unhandled_methods_.clear();
    viewport_ = RsxRect{};
    scissor_ = RsxRect{};
    clear_state_ = RsxClearState{};
    active_primitive_ = RsxPrimitive::Triangles;
    semaphore_offset_ = 0;
    commands_processed_ = 0;
    draws_issued_ = 0;
}

uint32_t RsxCommandProcessor::ReadRegister(uint32_t reg) const {
    auto it = regs_.find(reg);
    return it == regs_.end() ? 0u : it->second;
}

void RsxCommandProcessor::ProcessMethod(uint32_t method, uint32_t arg) {
    commands_processed_++;
    if (method == NV4097_NO_OPERATION) {
        return;
    }
    regs_[method] = arg;

    switch (method) {
        case NV4097_NO_OPERATION:
        case NV4097_SET_SURFACE_CLIP_HORIZ:
        case NV4097_SET_SURFACE_CLIP_VERT:
        case NV4097_SET_SURFACE_FORMAT:
        case NV4097_SET_SURFACE_COLOR_AOFFSET:
        case NV4097_SET_SURFACE_ZETA_OFFSET:
        case NV4097_SET_BLEND_ENABLE:
        case NV4097_SET_BLEND_FUNC_SFACTOR:
        case NV4097_SET_BLEND_FUNC_DFACTOR:
        case NV4097_SET_BLEND_EQUATION:
        case NV4097_SET_DEPTH_TEST_ENABLE:
        case NV4097_SET_DEPTH_FUNC:
        case NV4097_SET_DEPTH_MASK:
        case NV4097_SET_STENCIL_TEST_ENABLE:
        case NV4097_SET_CLEAR_RECT_HORIZONTAL:
        case NV4097_SET_CLEAR_RECT_VERTICAL:
        case NV4097_SET_SHADER_PROGRAM:
        case NV4097_SET_TRANSFORM_PROGRAM_LOAD:
        case NV4097_SET_TRANSFORM_CONSTANT_LOAD:
        case NV4097_CLEAR_REPORT_VALUE:
        case NV4097_SET_ALPHA_TEST_ENABLE:
        case NV4097_SET_ALPHA_FUNC:
        case NV4097_SET_ALPHA_REF:
        case NV4097_SET_COLOR_MASK:
        case NV4097_SET_FRONT_POLYGON_MODE:
        case NV4097_SET_BACK_POLYGON_MODE:
        case NV4097_SET_CULL_FACE:
        case NV4097_SET_FRONT_FACE:
        case NV4097_SET_CULL_FACE_ENABLE:
        case NV4097_SET_BLEND_COLOR:
        case NV4097_SET_STENCIL_MASK:
        case NV4097_SET_STENCIL_FUNC_REF:
        case NV4097_SET_STENCIL_FUNC_MASK:
        case NV4097_SET_STENCIL_OP_FAIL:
        case NV4097_SET_STENCIL_OP_ZFAIL:
        case NV4097_SET_STENCIL_OP_ZPASS:
        case NV4097_SET_DEPTH_BOUNDS_TEST_ENABLE:
        case NV4097_SET_DEPTH_BOUNDS_MIN:
        case NV4097_SET_DEPTH_BOUNDS_MAX:
        case NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE:
        case NV4097_SET_BACK_STENCIL_FUNC:
        case NV4097_SET_BACK_STENCIL_MASK:
        case NV4097_SET_LINE_WIDTH:
        case NV4097_SET_POINT_SIZE:
            break;
        case NV4097_SET_VIEWPORT_HORIZONTAL:
            viewport_.x = static_cast<uint16_t>(arg & 0xFFFFu);
            viewport_.width = static_cast<uint16_t>((arg >> 16) & 0xFFFFu);
            break;
        case NV4097_SET_VIEWPORT_VERTICAL:
            viewport_.y = static_cast<uint16_t>(arg & 0xFFFFu);
            viewport_.height = static_cast<uint16_t>((arg >> 16) & 0xFFFFu);
            break;
        case NV4097_SET_SCISSOR_HORIZONTAL:
            scissor_.x = static_cast<uint16_t>(arg & 0xFFFFu);
            scissor_.width = static_cast<uint16_t>((arg >> 16) & 0xFFFFu);
            break;
        case NV4097_SET_SCISSOR_VERTICAL:
            scissor_.y = static_cast<uint16_t>(arg & 0xFFFFu);
            scissor_.height = static_cast<uint16_t>((arg >> 16) & 0xFFFFu);
            break;
        case NV4097_SET_COLOR_CLEAR_VALUE: {
            // ARGB8 packed clear color
            clear_state_.color[3] = static_cast<float>((arg >> 24) & 0xFFu) / 255.0f;
            clear_state_.color[0] = static_cast<float>((arg >> 16) & 0xFFu) / 255.0f;
            clear_state_.color[1] = static_cast<float>((arg >> 8) & 0xFFu) / 255.0f;
            clear_state_.color[2] = static_cast<float>(arg & 0xFFu) / 255.0f;
            break;
        }
        case NV4097_SET_ZSTENCIL_CLEAR_VALUE: {
            clear_state_.stencil = static_cast<uint8_t>(arg & 0xFFu);
            const uint32_t z24 = (arg >> 8) & 0xFFFFFFu;
            clear_state_.depth = static_cast<float>(z24) / static_cast<float>(0xFFFFFFu);
            break;
        }
        case NV4097_CLEAR_SURFACE: {
            clear_state_.mask = arg;
            if (on_clear_) on_clear_(clear_state_);
            break;
        }
        case NV4097_SET_BEGIN_END: {
            if (arg >= 1 && arg <= 10) {
                active_primitive_ = static_cast<RsxPrimitive>(arg);
            }
            break;
        }
        case NV4097_DRAW_ARRAYS: {
            RsxDrawCall dc;
            dc.primitive = active_primitive_;
            dc.first = arg & 0xFFFFFFu;
            dc.count = ((arg >> 24) & 0xFFu) + 1u;
            dc.indexed = false;
            dc.viewport = viewport_;
            dc.scissor = scissor_;
            dc.depth_test = ReadRegister(NV4097_SET_DEPTH_TEST_ENABLE) != 0;
            dc.depth_write = ReadRegister(NV4097_SET_DEPTH_MASK) != 0;
            dc.stencil_test = ReadRegister(NV4097_SET_STENCIL_TEST_ENABLE) != 0;
            dc.blend_enable = ReadRegister(NV4097_SET_BLEND_ENABLE) != 0;
            dc.cull_face_enable = ReadRegister(NV4097_SET_CULL_FACE_ENABLE) != 0;
            dc.cull_face = ReadRegister(NV4097_SET_CULL_FACE) ? ReadRegister(NV4097_SET_CULL_FACE) : 0x0405u;
            dc.front_face = ReadRegister(NV4097_SET_FRONT_FACE) ? ReadRegister(NV4097_SET_FRONT_FACE) : 0x0901u;
            dc.color_mask = ReadRegister(NV4097_SET_COLOR_MASK) ? ReadRegister(NV4097_SET_COLOR_MASK) : 0x01010101u;
            dc.alpha_test_enable = ReadRegister(NV4097_SET_ALPHA_TEST_ENABLE) != 0;
            dc.depth_func = ReadRegister(NV4097_SET_DEPTH_FUNC) ? ReadRegister(NV4097_SET_DEPTH_FUNC) : 0x0201u;
            dc.blend_sfactor = ReadRegister(NV4097_SET_BLEND_FUNC_SFACTOR) ? ReadRegister(NV4097_SET_BLEND_FUNC_SFACTOR) : 0x0001u;
            dc.blend_dfactor = ReadRegister(NV4097_SET_BLEND_FUNC_DFACTOR);
            dc.blend_equation = ReadRegister(NV4097_SET_BLEND_EQUATION) ? ReadRegister(NV4097_SET_BLEND_EQUATION) : 0x8006u;
            dc.texture0_offset = ReadRegister(NV4097_SET_TEXTURE_OFFSET0);
            dc.texture0_format = ReadRegister(NV4097_SET_TEXTURE_FORMAT0);
            dc.poly_offset_fill_enable = ReadRegister(NV4097_SET_POLY_OFFSET_FILL_ENABLE) != 0;
            dc.logic_op_enable = ReadRegister(NV4097_SET_LOGIC_OP_ENABLE) != 0;
            dc.stencil_func = ReadRegister(NV4097_SET_STENCIL_FUNC) ? ReadRegister(NV4097_SET_STENCIL_FUNC) : 0x0207u;
            dc.stencil_mask = regs_.count(NV4097_SET_STENCIL_MASK) ? ReadRegister(NV4097_SET_STENCIL_MASK) : 0xFFu;
            dc.stencil_func_ref = ReadRegister(NV4097_SET_STENCIL_FUNC_REF);
            dc.stencil_func_mask = regs_.count(NV4097_SET_STENCIL_FUNC_MASK) ? ReadRegister(NV4097_SET_STENCIL_FUNC_MASK) : 0xFFu;
            dc.stencil_op_fail = ReadRegister(NV4097_SET_STENCIL_OP_FAIL) ? ReadRegister(NV4097_SET_STENCIL_OP_FAIL) : 0x1E00u;
            dc.stencil_op_zfail = ReadRegister(NV4097_SET_STENCIL_OP_ZFAIL) ? ReadRegister(NV4097_SET_STENCIL_OP_ZFAIL) : 0x1E00u;
            dc.stencil_op_zpass = ReadRegister(NV4097_SET_STENCIL_OP_ZPASS) ? ReadRegister(NV4097_SET_STENCIL_OP_ZPASS) : 0x1E00u;
            dc.depth_bounds_test = ReadRegister(NV4097_SET_DEPTH_BOUNDS_TEST_ENABLE) != 0;
            dc.two_sided_stencil = ReadRegister(NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE) != 0;
            dc.back_stencil_func = ReadRegister(NV4097_SET_BACK_STENCIL_FUNC) ? ReadRegister(NV4097_SET_BACK_STENCIL_FUNC) : 0x0207u;
            dc.back_stencil_mask = regs_.count(NV4097_SET_BACK_STENCIL_MASK) ? ReadRegister(NV4097_SET_BACK_STENCIL_MASK) : 0xFFu;
            dc.line_width = ReadRegister(NV4097_SET_LINE_WIDTH) ? ReadRegister(NV4097_SET_LINE_WIDTH) : 0x08u;
            dc.point_size = ReadRegister(NV4097_SET_POINT_SIZE) ? ReadRegister(NV4097_SET_POINT_SIZE) : 0x3F800000u;
            dc.blend_color = ReadRegister(NV4097_SET_BLEND_COLOR);
            dc.shade_mode = ReadRegister(NV4097_SET_SHADE_MODE) ? ReadRegister(NV4097_SET_SHADE_MODE) : 0x1D01u;
            dc.fog_mode = ReadRegister(NV4097_SET_FOG_MODE);
            dc.vertex0_offset = ReadRegister(NV4097_SET_VERTEX_DATA_ARRAY_OFFSET0);
            dc.vertex0_format = ReadRegister(NV4097_SET_VERTEX_DATA_ARRAY_FORMAT0);
            draws_issued_++;
            if (on_draw_) on_draw_(dc);
            break;
        }
        case NV4097_DRAW_INDEX_ARRAY: {
            RsxDrawCall dc;
            dc.primitive = active_primitive_;
            dc.first = arg & 0xFFFFFFu;
            dc.count = ((arg >> 24) & 0xFFu) + 1u;
            dc.indexed = true;
            dc.index_offset = dc.first;
            dc.viewport = viewport_;
            dc.scissor = scissor_;
            dc.depth_test = ReadRegister(NV4097_SET_DEPTH_TEST_ENABLE) != 0;
            dc.depth_write = ReadRegister(NV4097_SET_DEPTH_MASK) != 0;
            dc.stencil_test = ReadRegister(NV4097_SET_STENCIL_TEST_ENABLE) != 0;
            dc.blend_enable = ReadRegister(NV4097_SET_BLEND_ENABLE) != 0;
            dc.cull_face_enable = ReadRegister(NV4097_SET_CULL_FACE_ENABLE) != 0;
            dc.cull_face = ReadRegister(NV4097_SET_CULL_FACE) ? ReadRegister(NV4097_SET_CULL_FACE) : 0x0405u;
            dc.front_face = ReadRegister(NV4097_SET_FRONT_FACE) ? ReadRegister(NV4097_SET_FRONT_FACE) : 0x0901u;
            dc.color_mask = ReadRegister(NV4097_SET_COLOR_MASK) ? ReadRegister(NV4097_SET_COLOR_MASK) : 0x01010101u;
            dc.alpha_test_enable = ReadRegister(NV4097_SET_ALPHA_TEST_ENABLE) != 0;
            dc.depth_func = ReadRegister(NV4097_SET_DEPTH_FUNC) ? ReadRegister(NV4097_SET_DEPTH_FUNC) : 0x0201u;
            dc.blend_sfactor = ReadRegister(NV4097_SET_BLEND_FUNC_SFACTOR) ? ReadRegister(NV4097_SET_BLEND_FUNC_SFACTOR) : 0x0001u;
            dc.blend_dfactor = ReadRegister(NV4097_SET_BLEND_FUNC_DFACTOR);
            dc.blend_equation = ReadRegister(NV4097_SET_BLEND_EQUATION) ? ReadRegister(NV4097_SET_BLEND_EQUATION) : 0x8006u;
            dc.texture0_offset = ReadRegister(NV4097_SET_TEXTURE_OFFSET0);
            dc.texture0_format = ReadRegister(NV4097_SET_TEXTURE_FORMAT0);
            dc.poly_offset_fill_enable = ReadRegister(NV4097_SET_POLY_OFFSET_FILL_ENABLE) != 0;
            dc.logic_op_enable = ReadRegister(NV4097_SET_LOGIC_OP_ENABLE) != 0;
            dc.stencil_func = ReadRegister(NV4097_SET_STENCIL_FUNC) ? ReadRegister(NV4097_SET_STENCIL_FUNC) : 0x0207u;
            dc.stencil_mask = regs_.count(NV4097_SET_STENCIL_MASK) ? ReadRegister(NV4097_SET_STENCIL_MASK) : 0xFFu;
            dc.stencil_func_ref = ReadRegister(NV4097_SET_STENCIL_FUNC_REF);
            dc.stencil_func_mask = regs_.count(NV4097_SET_STENCIL_FUNC_MASK) ? ReadRegister(NV4097_SET_STENCIL_FUNC_MASK) : 0xFFu;
            dc.stencil_op_fail = ReadRegister(NV4097_SET_STENCIL_OP_FAIL) ? ReadRegister(NV4097_SET_STENCIL_OP_FAIL) : 0x1E00u;
            dc.stencil_op_zfail = ReadRegister(NV4097_SET_STENCIL_OP_ZFAIL) ? ReadRegister(NV4097_SET_STENCIL_OP_ZFAIL) : 0x1E00u;
            dc.stencil_op_zpass = ReadRegister(NV4097_SET_STENCIL_OP_ZPASS) ? ReadRegister(NV4097_SET_STENCIL_OP_ZPASS) : 0x1E00u;
            dc.depth_bounds_test = ReadRegister(NV4097_SET_DEPTH_BOUNDS_TEST_ENABLE) != 0;
            dc.two_sided_stencil = ReadRegister(NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE) != 0;
            dc.back_stencil_func = ReadRegister(NV4097_SET_BACK_STENCIL_FUNC) ? ReadRegister(NV4097_SET_BACK_STENCIL_FUNC) : 0x0207u;
            dc.back_stencil_mask = regs_.count(NV4097_SET_BACK_STENCIL_MASK) ? ReadRegister(NV4097_SET_BACK_STENCIL_MASK) : 0xFFu;
            dc.line_width = ReadRegister(NV4097_SET_LINE_WIDTH) ? ReadRegister(NV4097_SET_LINE_WIDTH) : 0x08u;
            dc.point_size = ReadRegister(NV4097_SET_POINT_SIZE) ? ReadRegister(NV4097_SET_POINT_SIZE) : 0x3F800000u;
            dc.blend_color = ReadRegister(NV4097_SET_BLEND_COLOR);
            dc.shade_mode = ReadRegister(NV4097_SET_SHADE_MODE) ? ReadRegister(NV4097_SET_SHADE_MODE) : 0x1D01u;
            dc.fog_mode = ReadRegister(NV4097_SET_FOG_MODE);
            dc.vertex0_offset = ReadRegister(NV4097_SET_VERTEX_DATA_ARRAY_OFFSET0);
            dc.vertex0_format = ReadRegister(NV4097_SET_VERTEX_DATA_ARRAY_FORMAT0);
            draws_issued_++;
            if (on_draw_) on_draw_(dc);
            break;
        }
        case NV4097_SET_SEMAPHORE_OFFSET:
            semaphore_offset_ = arg;
            break;
        case NV4097_BACK_END_WRITE_SEMAPHORE_RELEASE:
            if (on_semaphore_) on_semaphore_(semaphore_offset_, arg);
            break;
        case NV4097_GET_REPORT:
            if (on_report_) on_report_(arg & 0xFFFFFFu, (arg >> 24) & 0xFFu);
            break;
        default: {
            bool seen = false;
            for (uint32_t m : unhandled_methods_) {
                if (m == method) { seen = true; break; }
            }
            if (!seen) unhandled_methods_.push_back(method);
            break;
        }
    }
}

uint32_t RsxCommandProcessor::ProcessCommandBuffer(const uint32_t* words, size_t count) {
    uint32_t processed = 0;
    size_t i = 0;
    while (i < count) {
        const uint32_t header = words[i++];
        if (header == 0) continue;
        if (header & RSX_METHOD_JUMP) {
            // Recorded as handled jump; browser FIFO caller provides target buffer
            break;
        }
        const bool non_inc = (header & RSX_METHOD_NON_INC) != 0;
        const uint32_t arg_count = (header >> 18) & 0x7FFu;
        const uint32_t base_method = header & 0x1FFCu;

        for (uint32_t a = 0; a < arg_count && i < count; ++a) {
            const uint32_t method = non_inc ? base_method : (base_method + a * 4u);
            ProcessMethod(method, words[i++]);
            processed++;
        }
    }
    return processed;
}

} // namespace rpcs3_wasm::rsx
