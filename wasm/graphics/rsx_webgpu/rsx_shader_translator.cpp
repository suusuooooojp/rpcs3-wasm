#include "graphics/rsx_webgpu/rsx_shader_translator.h"

#include <algorithm>
#include <sstream>

namespace rpcs3_wasm::rsx {

uint32_t RsxShaderTranslator::HashWords(const uint32_t* words, size_t count) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < count; ++i) {
        h ^= words[i];
        h *= 16777619u;
    }
    return h;
}

std::string RsxShaderTranslator::FormatSwizzle(const uint8_t sw[4]) const {
    static const char kComp[4] = {'x', 'y', 'z', 'w'};
    std::string s;
    s.push_back('.');
    for (int i = 0; i < 4; ++i) {
        s.push_back(kComp[sw[i] & 3u]);
    }
    return s;
}

std::string RsxShaderTranslator::FormatWritemask(uint8_t mask) const {
    static const char kComp[4] = {'x', 'y', 'z', 'w'};
    if ((mask & 0xFu) == 0xFu) return "";
    std::string s = ".";
    for (int i = 0; i < 4; ++i) {
        if (mask & (1u << i)) s.push_back(kComp[i]);
    }
    return s.size() > 1 ? s : "";
}

std::string RsxShaderTranslator::FormatSrc(const RsxSrcOperand& src, RsxShaderStage stage, bool& uses_const) const {
    std::string expr;
    switch (src.type) {
        case RsxSrcRegType::Temp:
            expr = "r[" + std::to_string(src.index % 32u) + "]";
            break;
        case RsxSrcRegType::Input:
            if (stage == RsxShaderStage::Vertex) {
                expr = (src.index == 0) ? "in.position"
                     : (src.index == 1) ? "in.color"
                     : "in.texcoord0";
            } else {
                expr = (src.index == 0) ? "in.position"
                     : (src.index == 1) ? "in.color"
                     : "in.texcoord0";
            }
            break;
        case RsxSrcRegType::Const:
            uses_const = true;
            expr = "constants.data[" + std::to_string(src.index % 64u) + "]";
            break;
    }

    expr += FormatSwizzle(src.swizzle);
    if (src.abs_val) {
        expr = "abs(" + expr + ")";
    }
    if (src.negate) {
        expr = "(-(" + expr + "))";
    }
    return expr;
}

std::string RsxShaderTranslator::FormatDst(uint32_t idx, bool is_output, RsxShaderStage stage) const {
    if (!is_output) {
        return "r[" + std::to_string(idx % 32u) + "]";
    }
    if (stage == RsxShaderStage::Vertex) {
        if (idx == 0) return "out.position";
        if (idx == 1) return "out.color";
        return "out.texcoord0";
    }
    return "out_color";
}

std::string RsxShaderTranslator::EmitInstruction(
    const RsxShaderInsn& insn,
    RsxShaderStage stage,
    bool& uses_const,
    std::vector<uint32_t>& textures,
    std::vector<std::string>& errors) const {

    if (insn.op == RsxShaderOp::NOP) return "";
    if (insn.op == RsxShaderOp::UNSUPPORTED) {
        errors.push_back("Unsupported RSX shader opcode: 0x" + std::to_string(insn.raw_opcode));
        return "";
    }
    if (insn.op == RsxShaderOp::KIL) {
        return "    if (any(" + FormatSrc(insn.src[0], stage, uses_const) + " < vec4<f32>(0.0))) { discard; }\n";
    }
    if (insn.op == RsxShaderOp::IF) {
        return "    if ((" + FormatSrc(insn.src[0], stage, uses_const) + ").x != 0.0) {\n";
    }
    if (insn.op == RsxShaderOp::ELSE) {
        return "    } else {\n";
    }
    if (insn.op == RsxShaderOp::ENDIF) {
        return "    }\n";
    }

    const std::string dst = FormatDst(insn.dst_index, insn.dst_is_output, stage);
    const std::string mask = FormatWritemask(insn.writemask);
    const std::string s0 = insn.num_src > 0 ? FormatSrc(insn.src[0], stage, uses_const) : "vec4<f32>(0.0)";
    const std::string s1 = insn.num_src > 1 ? FormatSrc(insn.src[1], stage, uses_const) : "vec4<f32>(0.0)";
    const std::string s2 = insn.num_src > 2 ? FormatSrc(insn.src[2], stage, uses_const) : "vec4<f32>(0.0)";

    std::string rhs;
    switch (insn.op) {
        case RsxShaderOp::MOV: rhs = s0; break;
        case RsxShaderOp::ADD: rhs = "(" + s0 + " + " + s1 + ")"; break;
        case RsxShaderOp::MUL: rhs = "(" + s0 + " * " + s1 + ")"; break;
        case RsxShaderOp::MAD: rhs = "fma(" + s0 + ", " + s1 + ", " + s2 + ")"; break;
        case RsxShaderOp::DP3: rhs = "vec4<f32>(dot((" + s0 + ").xyz, (" + s1 + ").xyz))"; break;
        case RsxShaderOp::DP4: rhs = "vec4<f32>(dot(" + s0 + ", " + s1 + "))"; break;
        case RsxShaderOp::DPH: rhs = "vec4<f32>(dot(vec4<f32>((" + s0 + ").xyz, 1.0), " + s1 + "))"; break;
        case RsxShaderOp::DST: rhs = "vec4<f32>(1.0, (" + s0 + ").y * (" + s1 + ").y, (" + s0 + ").z, (" + s1 + ").w)"; break;
        case RsxShaderOp::SSG: rhs = "sign(" + s0 + ")"; break;
        case RsxShaderOp::LIT: rhs = "vec4<f32>(1.0, max((" + s0 + ").x, 0.0), select(0.0, pow(max((" + s0 + ").y, 1e-6), clamp((" + s0 + ").w, -128.0, 128.0)), (" + s0 + ").x > 0.0), 1.0)"; break;
        case RsxShaderOp::MIN: rhs = "min(" + s0 + ", " + s1 + ")"; break;
        case RsxShaderOp::MAX: rhs = "max(" + s0 + ", " + s1 + ")"; break;
        case RsxShaderOp::SLT: rhs = "select(vec4<f32>(0.0), vec4<f32>(1.0), " + s0 + " < " + s1 + ")"; break;
        case RsxShaderOp::SGE: rhs = "select(vec4<f32>(0.0), vec4<f32>(1.0), " + s0 + " >= " + s1 + ")"; break;
        case RsxShaderOp::SEQ: rhs = "select(vec4<f32>(0.0), vec4<f32>(1.0), " + s0 + " == " + s1 + ")"; break;
        case RsxShaderOp::SNE: rhs = "select(vec4<f32>(0.0), vec4<f32>(1.0), " + s0 + " != " + s1 + ")"; break;
        case RsxShaderOp::SGT: rhs = "select(vec4<f32>(0.0), vec4<f32>(1.0), " + s0 + " > " + s1 + ")"; break;
        case RsxShaderOp::SLE: rhs = "select(vec4<f32>(0.0), vec4<f32>(1.0), " + s0 + " <= " + s1 + ")"; break;
        case RsxShaderOp::LRP: rhs = "mix(" + s2 + ", " + s1 + ", " + s0 + ")"; break;
        case RsxShaderOp::POW: rhs = "pow(max(" + s0 + ", vec4<f32>(1e-6)), " + s1 + ")"; break;
        case RsxShaderOp::TXL:
            if (std::find(textures.begin(), textures.end(), insn.tex_unit) == textures.end()) {
                textures.push_back(insn.tex_unit);
            }
            rhs = "textureSampleLevel(tex" + std::to_string(insn.tex_unit) +
                  ", samp" + std::to_string(insn.tex_unit) + ", (" + s0 + ").xy, (" + s0 + ").w)";
            break;
        case RsxShaderOp::TXB:
            if (std::find(textures.begin(), textures.end(), insn.tex_unit) == textures.end()) {
                textures.push_back(insn.tex_unit);
            }
            rhs = "textureSampleBias(tex" + std::to_string(insn.tex_unit) +
                  ", samp" + std::to_string(insn.tex_unit) + ", (" + s0 + ").xy, (" + s0 + ").w)";
            break;
        case RsxShaderOp::RCP: rhs = "(vec4<f32>(1.0) / " + s0 + ")"; break;
        case RsxShaderOp::RSQ: rhs = "inverseSqrt(abs(" + s0 + "))"; break;
        case RsxShaderOp::FLR: rhs = "floor(" + s0 + ")"; break;
        case RsxShaderOp::FRC: rhs = "fract(" + s0 + ")"; break;
        case RsxShaderOp::EX2: rhs = "exp2(" + s0 + ")"; break;
        case RsxShaderOp::LG2: rhs = "log2(max(" + s0 + ", vec4<f32>(1e-6)))"; break;
        case RsxShaderOp::SIN: rhs = "sin(" + s0 + ")"; break;
        case RsxShaderOp::COS: rhs = "cos(" + s0 + ")"; break;
        case RsxShaderOp::TEX: {
            if (std::find(textures.begin(), textures.end(), insn.tex_unit) == textures.end()) {
                textures.push_back(insn.tex_unit);
            }
            rhs = "textureSample(tex" + std::to_string(insn.tex_unit) +
                  ", samp" + std::to_string(insn.tex_unit) +
                  ", (" + s0 + ").xy)";
            break;
        }
        case RsxShaderOp::TXP: {
            if (std::find(textures.begin(), textures.end(), insn.tex_unit) == textures.end()) {
                textures.push_back(insn.tex_unit);
            }
            rhs = "textureSample(tex" + std::to_string(insn.tex_unit) +
                  ", samp" + std::to_string(insn.tex_unit) +
                  ", (" + s0 + ").xy / max((" + s0 + ").w, 1e-6))";
            break;
        }
        default:
            errors.push_back("Unhandled RSX shader IR op");
            return "";
    }

    if (insn.saturate) {
        rhs = "clamp(" + rhs + ", vec4<f32>(0.0), vec4<f32>(1.0))";
    }
    if (!mask.empty()) {
        rhs = "(" + rhs + ")" + mask;
    }
    return "    " + dst + mask + " = " + rhs + ";\n";
}

WgslTranslationResult RsxShaderTranslator::TranslateIR(
    RsxShaderStage stage,
    const std::vector<RsxShaderInsn>& instructions,
    uint32_t hash_override) {

    uint32_t hash = hash_override;
    if (hash == 0) {
        std::vector<uint32_t> sig;
        sig.reserve(instructions.size() * 4 + 1);
        sig.push_back(static_cast<uint32_t>(stage));
        for (const auto& i : instructions) {
            sig.push_back(static_cast<uint32_t>(i.op));
            sig.push_back((i.dst_index << 8) | i.writemask | (i.dst_is_output ? 0x10000u : 0u));
            sig.push_back(i.num_src | (i.tex_unit << 8) | (i.saturate ? 0x10000u : 0u));
            sig.push_back(i.raw_opcode);
        }
        hash = HashWords(sig.data(), sig.size());
    }

    auto cached = cache_.find(hash);
    if (cached != cache_.end()) {
        WgslTranslationResult res = cached->second;
        res.from_cache = true;
        return res;
    }

    WgslTranslationResult result;
    result.stage = stage;
    result.program_hash = hash;
    result.instruction_count = static_cast<uint32_t>(instructions.size());

    bool uses_const = false;
    std::ostringstream body;
    for (const auto& insn : instructions) {
        body << EmitInstruction(insn, stage, uses_const, result.used_textures, result.errors);
        if (insn.is_end) break;
    }

    std::ostringstream out;
    out << "// Generated by rpcs3-wasm RSX -> WGSL Translator\n";
    out << "// Program Hash: 0x" << std::hex << hash << std::dec << "\n\n";

    if (uses_const) {
        out << "struct RsxConstants {\n";
        out << "    data: array<vec4<f32>, 64>,\n";
        out << "};\n";
        out << "@group(0) @binding(0) var<uniform> constants: RsxConstants;\n\n";
    }

    uint32_t binding_idx = 1;
    for (uint32_t tex_unit : result.used_textures) {
        out << "@group(0) @binding(" << binding_idx++ << ") var tex" << tex_unit << ": texture_2d<f32>;\n";
        out << "@group(0) @binding(" << binding_idx++ << ") var samp" << tex_unit << ": sampler;\n";
    }
    if (!result.used_textures.empty()) out << "\n";

    if (stage == RsxShaderStage::Vertex) {
        out << "struct VertexInput {\n";
        out << "    @location(0) position: vec4<f32>,\n";
        out << "    @location(1) color: vec4<f32>,\n";
        out << "    @location(2) texcoord0: vec4<f32>,\n";
        out << "};\n\n";
        out << "struct VertexOutput {\n";
        out << "    @builtin(position) position: vec4<f32>,\n";
        out << "    @location(0) color: vec4<f32>,\n";
        out << "    @location(1) texcoord0: vec4<f32>,\n";
        out << "};\n\n";
        out << "@vertex\n";
        out << "fn vs_main(in: VertexInput) -> VertexOutput {\n";
        out << "    var out: VertexOutput;\n";
        out << "    var r: array<vec4<f32>, 32>;\n";
        out << "    out.position = in.position;\n";
        out << "    out.color = in.color;\n";
        out << "    out.texcoord0 = in.texcoord0;\n";
        out << body.str();
        out << "    return out;\n";
        out << "}\n";
    } else {
        out << "struct FragmentInput {\n";
        out << "    @builtin(position) position: vec4<f32>,\n";
        out << "    @location(0) color: vec4<f32>,\n";
        out << "    @location(1) texcoord0: vec4<f32>,\n";
        out << "};\n\n";
        out << "@fragment\n";
        out << "fn fs_main(in: FragmentInput) -> @location(0) vec4<f32> {\n";
        out << "    var out_color: vec4<f32> = in.color;\n";
        out << "    var r: array<vec4<f32>, 32>;\n";
        out << body.str();
        out << "    return out_color;\n";
        out << "}\n";
    }

    result.wgsl = out.str();
    result.success = result.errors.empty();
    if (result.success) {
        cache_[hash] = result;
    }
    return result;
}

WgslTranslationResult RsxShaderTranslator::TranslateRawVertexProgram(const std::vector<uint32_t>& words) {
    if (words.empty() || (words.size() % 4u) != 0) {
        WgslTranslationResult err;
        err.stage = RsxShaderStage::Vertex;
        err.errors.push_back("Invalid RSX vertex program word count (must be non-empty multiple of 4)");
        return err;
    }

    std::vector<RsxShaderInsn> ir;
    for (size_t i = 0; i < words.size(); i += 4) {
        const uint32_t d1 = words[i + 1];
        const uint32_t d3 = words[i + 3];
        const uint32_t vec_op = (d1 >> 22) & 0x1Fu;
        const uint32_t sca_op = (d1 >> 27) & 0x1Fu;
        const uint32_t dst_reg = (d3 >> 2) & 0x1Fu;
        const bool is_end = (d3 & 1u) != 0;

        RsxShaderInsn insn;
        insn.raw_opcode = vec_op;
        insn.dst_index = dst_reg;
        insn.dst_is_output = (d3 & 0x80u) != 0;
        insn.writemask = static_cast<uint8_t>((d3 >> 13) & 0xFu);
        if (insn.writemask == 0) insn.writemask = 0xFu;
        insn.is_end = is_end;

        // Input source decoding (simplified NV4097 VP vec opcodes)
        insn.src[0].type = RsxSrcRegType::Input;
        insn.src[0].index = (words[i + 1] >> 8) & 0xFu;
        insn.src[1].type = RsxSrcRegType::Const;
        insn.src[1].index = (words[i + 1] >> 12) & 0x3Fu;
        insn.src[2].type = RsxSrcRegType::Temp;
        insn.src[2].index = (words[i + 2] >> 1) & 0x1Fu;

        switch (vec_op) {
            case 0x00: insn.op = (sca_op == 0x00) ? RsxShaderOp::NOP : RsxShaderOp::MOV; insn.num_src = 1; break;
            case 0x01: insn.op = RsxShaderOp::MOV; insn.num_src = 1; break;
            case 0x02: insn.op = RsxShaderOp::MUL; insn.num_src = 2; break;
            case 0x03: insn.op = RsxShaderOp::ADD; insn.num_src = 2; break;
            case 0x04: insn.op = RsxShaderOp::MAD; insn.num_src = 3; break;
            case 0x05: insn.op = RsxShaderOp::DP3; insn.num_src = 2; break;
            case 0x07: insn.op = RsxShaderOp::DP4; insn.num_src = 2; break;
            case 0x08: insn.op = RsxShaderOp::MIN; insn.num_src = 2; break;
            case 0x09: insn.op = RsxShaderOp::MAX; insn.num_src = 2; break;
            case 0x0A: insn.op = RsxShaderOp::SLT; insn.num_src = 2; break;
            case 0x0B: insn.op = RsxShaderOp::SGE; insn.num_src = 2; break;
            case 0x0D: insn.op = RsxShaderOp::FLR; insn.num_src = 1; break;
            case 0x0E: insn.op = RsxShaderOp::FRC; insn.num_src = 1; break;
            default:
                insn.op = RsxShaderOp::UNSUPPORTED;
                break;
        }
        ir.push_back(insn);
        if (is_end) break;
    }

    return TranslateIR(RsxShaderStage::Vertex, ir, HashWords(words.data(), words.size()));
}

WgslTranslationResult RsxShaderTranslator::TranslateRawFragmentProgram(const std::vector<uint32_t>& words) {
    if (words.empty() || (words.size() % 4u) != 0) {
        WgslTranslationResult err;
        err.stage = RsxShaderStage::Fragment;
        err.errors.push_back("Invalid RSX fragment program word count (must be non-empty multiple of 4)");
        return err;
    }

    std::vector<RsxShaderInsn> ir;
    for (size_t i = 0; i < words.size(); i += 4) {
        const uint32_t d0 = words[i];
        const uint32_t op = (d0 >> 24) & 0x3Fu;
        const bool is_end = (d0 & 1u) != 0;

        RsxShaderInsn insn;
        insn.raw_opcode = op;
        insn.dst_index = (d0 >> 1) & 0x3Fu;
        insn.dst_is_output = (insn.dst_index == 0);
        insn.writemask = static_cast<uint8_t>((d0 >> 9) & 0xFu);
        if (insn.writemask == 0) insn.writemask = 0xFu;
        insn.saturate = ((d0 >> 13) & 1u) != 0;
        insn.tex_unit = (d0 >> 17) & 0xFu;
        insn.is_end = is_end;

        insn.src[0].type = RsxSrcRegType::Input;
        insn.src[0].index = (words[i + 1] >> 0) & 0xFu;
        insn.src[1].type = RsxSrcRegType::Temp;
        insn.src[1].index = (words[i + 2] >> 0) & 0x1Fu;
        insn.src[2].type = RsxSrcRegType::Temp;
        insn.src[2].index = (words[i + 3] >> 0) & 0x1Fu;

        switch (op) {
            case 0x00: insn.op = RsxShaderOp::NOP; insn.num_src = 0; break;
            case 0x01: insn.op = RsxShaderOp::MOV; insn.num_src = 1; break;
            case 0x02: insn.op = RsxShaderOp::MUL; insn.num_src = 2; break;
            case 0x03: insn.op = RsxShaderOp::ADD; insn.num_src = 2; break;
            case 0x04: insn.op = RsxShaderOp::MAD; insn.num_src = 3; break;
            case 0x05: insn.op = RsxShaderOp::DP3; insn.num_src = 2; break;
            case 0x06: insn.op = RsxShaderOp::DP4; insn.num_src = 2; break;
            case 0x09: insn.op = RsxShaderOp::MIN; insn.num_src = 2; break;
            case 0x0A: insn.op = RsxShaderOp::MAX; insn.num_src = 2; break;
            case 0x0E: insn.op = RsxShaderOp::RCP; insn.num_src = 1; break;
            case 0x0F: insn.op = RsxShaderOp::RSQ; insn.num_src = 1; break;
            case 0x17: insn.op = RsxShaderOp::TEX; insn.num_src = 1; break;
            case 0x18: insn.op = RsxShaderOp::TXP; insn.num_src = 1; break;
            case 0x20: insn.op = RsxShaderOp::KIL; insn.num_src = 1; break;
            case 0x25: insn.op = RsxShaderOp::FLR; insn.num_src = 1; break;
            case 0x26: insn.op = RsxShaderOp::FRC; insn.num_src = 1; break;
            case 0x2C: insn.op = RsxShaderOp::COS; insn.num_src = 1; break;
            case 0x2D: insn.op = RsxShaderOp::SIN; insn.num_src = 1; break;
            default:
                insn.op = RsxShaderOp::UNSUPPORTED;
                break;
        }
        ir.push_back(insn);
        if (is_end) break;
    }

    return TranslateIR(RsxShaderStage::Fragment, ir, HashWords(words.data(), words.size()));
}

WgslTranslationResult RsxShaderTranslator::GetDefaultVertexShader() {
    RsxShaderInsn mov_pos;
    mov_pos.op = RsxShaderOp::MOV;
    mov_pos.dst_is_output = true;
    mov_pos.dst_index = 0;
    mov_pos.src[0].type = RsxSrcRegType::Input;
    mov_pos.src[0].index = 0;
    mov_pos.num_src = 1;
    mov_pos.is_end = true;
    return TranslateIR(RsxShaderStage::Vertex, {mov_pos}, 0x50533356u);
}

WgslTranslationResult RsxShaderTranslator::GetDefaultFragmentShader() {
    RsxShaderInsn mov_col;
    mov_col.op = RsxShaderOp::MOV;
    mov_col.dst_is_output = true;
    mov_col.dst_index = 0;
    mov_col.src[0].type = RsxSrcRegType::Input;
    mov_col.src[0].index = 1;
    mov_col.num_src = 1;
    mov_col.is_end = true;
    return TranslateIR(RsxShaderStage::Fragment, {mov_col}, 0x50533346u);
}

void RsxShaderTranslator::ClearCache() {
    cache_.clear();
}

} // namespace rpcs3_wasm::rsx
