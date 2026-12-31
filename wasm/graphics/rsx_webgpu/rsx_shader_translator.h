#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rpcs3_wasm::rsx {

// Intermediate instruction representation for RSX VP / FP shader translation to WGSL.
enum class RsxShaderStage : uint32_t {
    Vertex = 0,
    Fragment = 1
};

enum class RsxShaderOp : uint32_t {
    NOP = 0,
    MOV,
    ADD,
    MUL,
    MAD,
    DP3,
    DP4,
    DPH,
    DST,
    SSG,
    LIT,
    MIN,
    MAX,
    SLT,
    SGE,
    SEQ,
    SNE,
    SGT,
    SLE,
    LRP,
    POW,
    RCP,
    RSQ,
    FLR,
    FRC,
    EX2,
    LG2,
    SIN,
    COS,
    TEX,
    TXP,
    TXL,
    TXB,
    KIL,
    SUB,
    SFL,
    STR,
    ABS,
    NRM,
    DDX,
    DDY,
    PK4UB,
    UP4UB,
    IF,
    ELSE,
    ENDIF,
    LOOP,
    ENDLOOP,
    REP,
    ENDREP,
    BRK,
    CONT,
    RET,
    UNSUPPORTED
};

enum class RsxSrcRegType : uint32_t {
    Temp = 0,
    Input = 1,
    Const = 2
};

struct RsxSrcOperand {
    RsxSrcRegType type = RsxSrcRegType::Temp;
    uint32_t index = 0;
    uint8_t swizzle[4] = {0, 1, 2, 3}; // 0=x,1=y,2=z,3=w
    bool negate = false;
    bool abs_val = false;
};

struct RsxShaderInsn {
    RsxShaderOp op = RsxShaderOp::NOP;
    uint32_t dst_index = 0;
    bool dst_is_output = false;
    uint8_t writemask = 0xF; // bit0=x, bit1=y, bit2=z, bit3=w
    bool saturate = false;
    RsxSrcOperand src[3];
    uint32_t num_src = 0;
    uint32_t tex_unit = 0;
    bool is_end = false;
    uint32_t raw_opcode = 0;
};

struct WgslTranslationResult {
    bool success = false;
    RsxShaderStage stage = RsxShaderStage::Vertex;
    uint32_t program_hash = 0;
    std::string wgsl;
    std::vector<uint32_t> used_textures;
    std::vector<std::string> warnings;
    std::vector<std::string> errors;
    uint32_t instruction_count = 0;
    bool from_cache = false;
};

class RsxShaderTranslator {
public:
    RsxShaderTranslator() = default;

    // Translates structured RSX IR instructions into valid WGSL.
    WgslTranslationResult TranslateIR(
        RsxShaderStage stage,
        const std::vector<RsxShaderInsn>& instructions,
        uint32_t hash_override = 0);

    // Parses raw NV4097 Vertex Program 128-bit words into IR, then translates to WGSL.
    WgslTranslationResult TranslateRawVertexProgram(const std::vector<uint32_t>& words);

    // Parses raw NV4097 Fragment Program 128-bit words into IR, then translates to WGSL.
    WgslTranslationResult TranslateRawFragmentProgram(const std::vector<uint32_t>& words);

    // Built-in default shaders for initial frame bring-up.
    WgslTranslationResult GetDefaultVertexShader();
    WgslTranslationResult GetDefaultFragmentShader();

    void ClearCache();
    size_t CacheSize() const { return cache_.size(); }

    static uint32_t HashWords(const uint32_t* words, size_t count);

private:
    std::string FormatSwizzle(const uint8_t sw[4]) const;
    std::string FormatWritemask(uint8_t mask) const;
    std::string FormatSrc(const RsxSrcOperand& src, RsxShaderStage stage, bool& uses_const) const;
    std::string FormatDst(uint32_t idx, bool is_output, RsxShaderStage stage) const;
    std::string EmitInstruction(const RsxShaderInsn& insn, RsxShaderStage stage,
                                bool& uses_const, std::vector<uint32_t>& textures,
                                std::vector<std::string>& errors) const;

    std::unordered_map<uint32_t, WgslTranslationResult> cache_;
};

} // namespace rpcs3_wasm::rsx
