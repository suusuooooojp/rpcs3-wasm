#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rpcs3_wasm::rsx {

// Core NV4097 register offsets (matching upstream rpcs3/Emu/RSX/gcm_enums.h)
inline constexpr uint32_t NV4097_NO_OPERATION              = 0x0100;
inline constexpr uint32_t NV4097_SET_SURFACE_FORMAT        = 0x0208;
inline constexpr uint32_t NV4097_SET_SURFACE_CLIP_HORIZ    = 0x0200;
inline constexpr uint32_t NV4097_SET_SURFACE_CLIP_VERT     = 0x0204;
inline constexpr uint32_t NV4097_SET_SURFACE_COLOR_AOFFSET = 0x0210;
inline constexpr uint32_t NV4097_SET_SURFACE_ZETA_OFFSET   = 0x0214;
inline constexpr uint32_t NV4097_SET_BLEND_ENABLE          = 0x0310;
inline constexpr uint32_t NV4097_SET_BLEND_FUNC_SFACTOR    = 0x0344;
inline constexpr uint32_t NV4097_SET_BLEND_FUNC_DFACTOR    = 0x0348;
inline constexpr uint32_t NV4097_SET_BLEND_EQUATION        = 0x0350;
inline constexpr uint32_t NV4097_SET_DEPTH_TEST_ENABLE     = 0x0A74;
inline constexpr uint32_t NV4097_SET_DEPTH_FUNC            = 0x0A6C;
inline constexpr uint32_t NV4097_SET_DEPTH_MASK            = 0x0A70;
inline constexpr uint32_t NV4097_SET_TEXTURE_OFFSET0       = 0x1A00;
inline constexpr uint32_t NV4097_SET_TEXTURE_FORMAT0       = 0x1A04;
inline constexpr uint32_t NV4097_SET_POLY_OFFSET_FILL_ENABLE = 0x0A60;
inline constexpr uint32_t NV4097_SET_POLY_OFFSET_FACTOR    = 0x0A78;
inline constexpr uint32_t NV4097_SET_POLY_OFFSET_BIAS      = 0x0A7C;
inline constexpr uint32_t NV4097_SET_LOGIC_OP_ENABLE       = 0x0368;
inline constexpr uint32_t NV4097_SET_STENCIL_FUNC          = 0x0330;
inline constexpr uint32_t NV4097_SET_SHADE_MODE            = 0x0370;
inline constexpr uint32_t NV4097_SET_FOG_MODE              = 0x029C;
inline constexpr uint32_t NV4097_SET_VERTEX_DATA_ARRAY_OFFSET0 = 0x1680;
inline constexpr uint32_t NV4097_SET_VERTEX_DATA_ARRAY_FORMAT0 = 0x1740;
inline constexpr uint32_t NV4097_SET_STENCIL_TEST_ENABLE   = 0x0360;
inline constexpr uint32_t NV4097_SET_SCISSOR_HORIZONTAL    = 0x08C0;
inline constexpr uint32_t NV4097_SET_SCISSOR_VERTICAL      = 0x08C4;
inline constexpr uint32_t NV4097_SET_VIEWPORT_HORIZONTAL   = 0x0A00;
inline constexpr uint32_t NV4097_SET_VIEWPORT_VERTICAL     = 0x0A04;
inline constexpr uint32_t NV4097_SET_CLEAR_RECT_HORIZONTAL = 0x1D98;
inline constexpr uint32_t NV4097_SET_CLEAR_RECT_VERTICAL   = 0x1D9C;
inline constexpr uint32_t NV4097_CLEAR_SURFACE             = 0x1D94;
inline constexpr uint32_t NV4097_SET_COLOR_CLEAR_VALUE     = 0x1D90;
inline constexpr uint32_t NV4097_SET_ZSTENCIL_CLEAR_VALUE  = 0x1D8C;
inline constexpr uint32_t NV4097_SET_BEGIN_END             = 0x1808;
inline constexpr uint32_t NV4097_DRAW_ARRAYS               = 0x1814;
inline constexpr uint32_t NV4097_DRAW_INDEX_ARRAY          = 0x1824;
inline constexpr uint32_t NV4097_SET_SHADER_PROGRAM        = 0x08E4;
inline constexpr uint32_t NV4097_SET_TRANSFORM_PROGRAM_LOAD= 0x1E9C;
inline constexpr uint32_t NV4097_SET_TRANSFORM_CONSTANT_LOAD = 0x1EFC;
inline constexpr uint32_t NV4097_SET_SEMAPHORE_OFFSET      = 0x1D6C;
inline constexpr uint32_t NV4097_BACK_END_WRITE_SEMAPHORE_RELEASE = 0x1D70;
inline constexpr uint32_t NV4097_GET_REPORT                = 0x17C8;
inline constexpr uint32_t NV4097_CLEAR_REPORT_VALUE        = 0x17CC;
inline constexpr uint32_t NV4097_SET_ALPHA_TEST_ENABLE     = 0x0304;
inline constexpr uint32_t NV4097_SET_ALPHA_FUNC            = 0x0308;
inline constexpr uint32_t NV4097_SET_ALPHA_REF             = 0x030C;
inline constexpr uint32_t NV4097_SET_COLOR_MASK            = 0x032C;
inline constexpr uint32_t NV4097_SET_FRONT_POLYGON_MODE    = 0x0368;
inline constexpr uint32_t NV4097_SET_BACK_POLYGON_MODE     = 0x036C;
inline constexpr uint32_t NV4097_SET_CULL_FACE             = 0x1830;
inline constexpr uint32_t NV4097_SET_FRONT_FACE            = 0x1834;
inline constexpr uint32_t NV4097_SET_CULL_FACE_ENABLE      = 0x183C;
inline constexpr uint32_t NV4097_SET_BLEND_COLOR           = 0x0314;
inline constexpr uint32_t NV4097_SET_STENCIL_MASK          = 0x037C;
inline constexpr uint32_t NV4097_SET_STENCIL_FUNC_REF      = 0x0380;
inline constexpr uint32_t NV4097_SET_STENCIL_FUNC_MASK     = 0x0384;
inline constexpr uint32_t NV4097_SET_STENCIL_OP_FAIL       = 0x0388;
inline constexpr uint32_t NV4097_SET_STENCIL_OP_ZFAIL      = 0x038C;
inline constexpr uint32_t NV4097_SET_STENCIL_OP_ZPASS      = 0x0390;
inline constexpr uint32_t NV4097_SET_DEPTH_BOUNDS_TEST_ENABLE = 0x0A68;
inline constexpr uint32_t NV4097_SET_DEPTH_BOUNDS_MIN      = 0x0A80;
inline constexpr uint32_t NV4097_SET_DEPTH_BOUNDS_MAX      = 0x0A84;
inline constexpr uint32_t NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE = 0x0394;
inline constexpr uint32_t NV4097_SET_BACK_STENCIL_FUNC     = 0x0398;
inline constexpr uint32_t NV4097_SET_BACK_STENCIL_MASK     = 0x039C;
inline constexpr uint32_t NV4097_SET_LINE_WIDTH            = 0x03A0;
inline constexpr uint32_t NV4097_SET_POINT_SIZE            = 0x03A4;

// FIFO jump/call/return tags
inline constexpr uint32_t RSX_METHOD_NON_INC = 0x40000000u;
inline constexpr uint32_t RSX_METHOD_JUMP    = 0x20000000u;
inline constexpr uint32_t RSX_METHOD_CALL    = 0x00000002u;
inline constexpr uint32_t RSX_METHOD_RETURN  = 0x00020000u;

enum class RsxPrimitive : uint32_t {
    Points = 1,
    Lines = 2,
    LineLoop = 3,
    LineStrip = 4,
    Triangles = 5,
    TriangleStrip = 6,
    TriangleFan = 7,
    Quads = 8,
    QuadStrip = 9,
    Polygon = 10
};

enum class RsxSurfaceColorFormat : uint32_t {
    X1R5G5B5_Z1R5G5B5 = 1,
    X1R5G5B5_O1R5G5B5 = 2,
    R5G6B5            = 3,
    X8R8G8B8_Z8R8G8B8 = 4,
    X8R8G8B8_O8R8G8B8 = 5,
    A8R8G8B8          = 8,
    B8                = 9,
    G8B8              = 10,
    F_W16Z16Y16X16    = 11,
    F_W32Z32Y32X32    = 12,
    F_X32             = 13,
    X8B8G8R8_Z8B8G8R8 = 14,
    X8B8G8R8_O8B8G8R8 = 15,
    A8B8G8R8          = 16
};

enum class RsxSurfaceDepthFormat : uint32_t {
    Z16     = 1,
    Z24S8   = 2
};

struct RsxClearState {
    uint32_t mask = 0;
    float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float depth = 1.0f;
    uint8_t stencil = 0;
};

struct RsxRect {
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t width = 1280;
    uint16_t height = 720;
};

struct RsxDrawCall {
    RsxPrimitive primitive = RsxPrimitive::Triangles;
    uint32_t first = 0;
    uint32_t count = 0;
    bool indexed = false;
    uint32_t index_offset = 0;
    RsxRect viewport;
    RsxRect scissor;
    bool depth_test = false;
    bool depth_write = true;
    bool stencil_test = false;
    bool blend_enable = false;
    bool cull_face_enable = false;
    uint32_t cull_face = 0x0405u;  // GL_BACK
    uint32_t front_face = 0x0901u; // GL_CCW
    uint32_t color_mask = 0x01010101u;
    bool alpha_test_enable = false;
    uint32_t depth_func = 0x0201u;     // GL_LESS
    uint32_t blend_sfactor = 0x0001u;  // GL_ONE
    uint32_t blend_dfactor = 0x0000u;  // GL_ZERO
    uint32_t blend_equation = 0x8006u; // GL_FUNC_ADD
    uint32_t texture0_offset = 0;
    uint32_t texture0_format = 0;
    bool poly_offset_fill_enable = false;
    bool logic_op_enable = false;
    uint32_t stencil_func = 0x0207u; // GL_ALWAYS
    uint32_t stencil_mask = 0xFFu;
    uint32_t stencil_func_ref = 0u;
    uint32_t stencil_func_mask = 0xFFu;
    uint32_t stencil_op_fail = 0x1E00u;  // GL_KEEP
    uint32_t stencil_op_zfail = 0x1E00u; // GL_KEEP
    uint32_t stencil_op_zpass = 0x1E00u; // GL_KEEP
    bool depth_bounds_test = false;
    bool two_sided_stencil = false;
    uint32_t back_stencil_func = 0x0207u;
    uint32_t back_stencil_mask = 0xFFu;
    uint32_t line_width = 0x08u; // 1.0 in 3-bit fixed
    uint32_t point_size = 0x3F800000u; // 1.0f
    uint32_t blend_color = 0u;
    uint32_t shade_mode = 0x1D01u;   // GL_SMOOTH
    uint32_t fog_mode = 0;
    uint32_t vertex0_offset = 0;
    uint32_t vertex0_format = 0;
    uint32_t vp_hash = 0;
    uint32_t fp_hash = 0;
};

struct RsxCapabilityReport {
    bool webgpu_available = false;
    bool supports_bc_textures = false;
    bool supports_timestamp_query = false;
    bool supports_depth24plus_stencil8 = true;
    bool supports_float32_filterable = false;
    uint32_t max_texture_dimension_2d = 8192;
    uint32_t max_bind_groups = 4;
    uint32_t max_vertex_buffers = 8;
    std::vector<std::string> warnings;
    std::vector<std::string> unsupported_features;
};

} // namespace rpcs3_wasm::rsx
