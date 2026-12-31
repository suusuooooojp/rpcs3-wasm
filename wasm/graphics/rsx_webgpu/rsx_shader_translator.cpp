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
        case RsxShaderOp::SUB: rhs = "(" + s0 + " - " + s1 + ")"; break;
        case RsxShaderOp::SFL: rhs = "vec4<f32>(0.0)"; break;
        case RsxShaderOp::STR: rhs = "vec4<f32>(1.0)"; break;
        case RsxShaderOp::ABS: rhs = "abs(" + s0 + ")"; break;
        case RsxShaderOp::NRM: rhs = "vec4<f32>(normalize((" + s0 + ").xyz), 1.0)"; break;
        case RsxShaderOp::DDX: rhs = "dpdx(" + s0 + ")"; break;
        case RsxShaderOp::DDY: rhs = "dpdy(" + s0 + ")"; break;
        case RsxShaderOp::PK4UB: rhs = "vec4<f32>(bitcast<f32>(pack4x8unorm(" + s0 + ")))"; break;
        case RsxShaderOp::UP4UB: rhs = "unpack4x8unorm(bitcast<u32>((" + s0 + ").x))"; break;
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

    enum class CfKind : uint8_t { If, Else, Loop, Rep };
    std::vector<CfKind> cf_stack;
    uint32_t loop_counter = 0;

    auto make_indent = [](size_t depth) -> std::string {
        return std::string((depth + 1u) * 4u, ' ');
    };
    auto in_loop = [&cf_stack]() -> bool {
        for (auto it = cf_stack.rbegin(); it != cf_stack.rend(); ++it) {
            if (*it == CfKind::Loop || *it == CfKind::Rep) return true;
        }
        return false;
    };

    bool uses_const = false;
    std::ostringstream body;
    for (const auto& insn : instructions) {
        switch (insn.op) {
            case RsxShaderOp::IF: {
                body << make_indent(cf_stack.size())
                     << "if ((" << FormatSrc(insn.src[0], stage, uses_const) << ").x != 0.0) {\n";
                cf_stack.push_back(CfKind::If);
                break;
            }
            case RsxShaderOp::ELSE: {
                if (cf_stack.empty() || cf_stack.back() != CfKind::If) {
                    result.errors.push_back("NV4097 ELSE without matching IF");
                } else {
                    cf_stack.back() = CfKind::Else;
                    body << make_indent(cf_stack.size() - 1u) << "} else {\n";
                }
                break;
            }
            case RsxShaderOp::ENDIF: {
                if (cf_stack.empty() || (cf_stack.back() != CfKind::If && cf_stack.back() != CfKind::Else)) {
                    result.errors.push_back("NV4097 ENDIF without matching IF/ELSE");
                } else {
                    cf_stack.pop_back();
                    body << make_indent(cf_stack.size()) << "}\n";
                }
                break;
            }
            case RsxShaderOp::LOOP: {
                const uint32_t id = loop_counter++;
                const std::string cnt = FormatSrc(insn.src[0], stage, uses_const);
                body << make_indent(cf_stack.size())
                     << "for (var _loop_" << id << ": u32 = 0u; _loop_" << id
                     << " < max(u32((" << cnt << ").x), 1u); _loop_" << id
                     << " = _loop_" << id << " + 1u) {\n";
                cf_stack.push_back(CfKind::Loop);
                break;
            }
            case RsxShaderOp::ENDLOOP: {
                if (cf_stack.empty() || cf_stack.back() != CfKind::Loop) {
                    result.errors.push_back("NV4097 ENDLOOP without matching LOOP");
                } else {
                    cf_stack.pop_back();
                    body << make_indent(cf_stack.size()) << "}\n";
                }
                break;
            }
            case RsxShaderOp::REP: {
                const uint32_t id = loop_counter++;
                const std::string cnt = FormatSrc(insn.src[0], stage, uses_const);
                body << make_indent(cf_stack.size())
                     << "for (var _rep_" << id << ": u32 = 0u; _rep_" << id
                     << " < u32(max((" << cnt << ").x, 0.0)); _rep_" << id
                     << " = _rep_" << id << " + 1u) {\n";
                cf_stack.push_back(CfKind::Rep);
                break;
            }
            case RsxShaderOp::ENDREP: {
                if (cf_stack.empty() || cf_stack.back() != CfKind::Rep) {
                    result.errors.push_back("NV4097 ENDREP without matching REP");
                } else {
                    cf_stack.pop_back();
                    body << make_indent(cf_stack.size()) << "}\n";
                }
                break;
            }
            case RsxShaderOp::BRK: {
                if (!in_loop()) {
                    result.errors.push_back("NV4097 BRK outside LOOP/REP");
                } else {
                    body << make_indent(cf_stack.size()) << "break;\n";
                }
                break;
            }
            case RsxShaderOp::CONT: {
                if (!in_loop()) {
                    result.errors.push_back("NV4097 CONT outside LOOP/REP");
                } else {
                    body << make_indent(cf_stack.size()) << "continue;\n";
                }
                break;
            }
            case RsxShaderOp::RET: {
                body << make_indent(cf_stack.size()) << "return out;\n";
                break;
            }
            default: {
                std::string line = EmitInstruction(insn, stage, uses_const, result.used_textures, result.errors);
                if (!line.empty() && !cf_stack.empty() && line.size() >= 4u && line.substr(0, 4) == "    ") {
                    line = make_indent(cf_stack.size()) + line.substr(4);
                }
                body << line;
                break;
            }
        }
        if (insn.is_end) break;
    }
    if (!cf_stack.empty()) {
        result.errors.push_back("Unclosed NV4097 control-flow block(s): " + std::to_string(cf_stack.size()));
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

    auto decode_src_type = [](uint32_t t) -> RsxSrcRegType {
        switch (t & 0x3u) {
            case 1: return RsxSrcRegType::Temp;
            case 2: return RsxSrcRegType::Input;
            case 3: return RsxSrcRegType::Const;
            default: return RsxSrcRegType::Temp;
        }
    };
    auto decode_swz = [](uint32_t s, uint8_t out[4]) {
        out[0] = static_cast<uint8_t>((s >> 6) & 0x3u);
        out[1] = static_cast<uint8_t>((s >> 4) & 0x3u);
        out[2] = static_cast<uint8_t>((s >> 2) & 0x3u);
        out[3] = static_cast<uint8_t>((s >> 0) & 0x3u);
    };

    std::vector<RsxShaderInsn> ir;
    for (size_t i = 0; i < words.size(); i += 4) {
        const uint32_t d0 = words[i + 0];
        const uint32_t d1 = words[i + 1];
        const uint32_t d2 = words[i + 2];
        const uint32_t d3 = words[i + 3];

        const uint32_t vec_op = (d1 >> 22) & 0x1Fu;
        const uint32_t sca_op = (d1 >> 27) & 0x1Fu;
        const uint32_t input_src = (d1 >> 8) & 0xFu;
        const uint32_t const_src = (d1 >> 12) & 0x1FFu;
        const uint32_t dst_reg = (d3 >> 2) & 0x1Fu;
        const bool dst_is_output = (d3 & 0x80u) != 0u;
        const bool is_end = (d3 & 1u) != 0u;
        const uint8_t vec_mask = static_cast<uint8_t>((d3 >> 13) & 0xFu);
        const uint8_t sca_mask = static_cast<uint8_t>((d3 >> 9) & 0xFu);

        // NV40 VP source packing (src0 in d1/d2, src1 in d2, src2 in d2/d3)
        const uint32_t s0_type = (d1 >> 0) & 0x3u;
        const uint32_t s0_tmp  = (d1 >> 2) & 0x1Fu;
        const uint32_t s0_swz  = (d2 >> 24) & 0xFFu;
        const bool s0_neg      = ((d0 >> 29) & 1u) != 0u;
        const bool s0_abs      = ((d0 >> 21) & 1u) != 0u;

        const uint32_t s1_type = (d2 >> 16) & 0x3u;
        const uint32_t s1_tmp  = (d2 >> 18) & 0x1Fu;
        const uint32_t s1_swz  = (d2 >> 8) & 0xFFu;
        const bool s1_neg      = ((d0 >> 28) & 1u) != 0u;
        const bool s1_abs      = ((d0 >> 22) & 1u) != 0u;

        const uint32_t s2_type = (d3 >> 30) & 0x3u;
        const uint32_t s2_tmp  = (d2 >> 1) & 0x1Fu;
        const uint32_t s2_swz  = (d2 >> 0) & 0xFFu;
        const bool s2_neg      = ((d0 >> 27) & 1u) != 0u;
        const bool s2_abs      = ((d0 >> 23) & 1u) != 0u;

        auto fill_sources = [&](RsxShaderInsn& insn) {
            insn.src[0].type = decode_src_type(s0_type);
            insn.src[0].index = (insn.src[0].type == RsxSrcRegType::Input) ? input_src
                               : (insn.src[0].type == RsxSrcRegType::Const) ? const_src : s0_tmp;
            insn.src[0].negate = s0_neg;
            insn.src[0].abs_val = s0_abs;
            decode_swz(s0_swz, insn.src[0].swizzle);

            insn.src[1].type = decode_src_type(s1_type);
            insn.src[1].index = (insn.src[1].type == RsxSrcRegType::Input) ? input_src
                               : (insn.src[1].type == RsxSrcRegType::Const) ? const_src : s1_tmp;
            insn.src[1].negate = s1_neg;
            insn.src[1].abs_val = s1_abs;
            decode_swz(s1_swz, insn.src[1].swizzle);

            insn.src[2].type = decode_src_type(s2_type);
            insn.src[2].index = (insn.src[2].type == RsxSrcRegType::Input) ? input_src
                               : (insn.src[2].type == RsxSrcRegType::Const) ? const_src : s2_tmp;
            insn.src[2].negate = s2_neg;
            insn.src[2].abs_val = s2_abs;
            decode_swz(s2_swz, insn.src[2].swizzle);
        };

        // 1. Vector slot
        if (vec_op != 0x00 || sca_op == 0x00) {
            RsxShaderInsn insn;
            insn.raw_opcode = vec_op;
            insn.dst_index = dst_reg;
            insn.dst_is_output = dst_is_output;
            insn.writemask = (vec_mask == 0) ? 0xFu : vec_mask;
            insn.is_end = is_end && (sca_op == 0x00);
            fill_sources(insn);

            switch (vec_op) {
                case 0x00: insn.op = RsxShaderOp::NOP; insn.num_src = 0; break;
                case 0x01: insn.op = RsxShaderOp::MOV; insn.num_src = 1; break;
                case 0x02: insn.op = RsxShaderOp::MUL; insn.num_src = 2; break;
                case 0x03: insn.op = RsxShaderOp::ADD; insn.num_src = 2; break;
                case 0x04: insn.op = RsxShaderOp::MAD; insn.num_src = 3; break;
                case 0x05: insn.op = RsxShaderOp::DP3; insn.num_src = 2; break;
                case 0x06: insn.op = RsxShaderOp::DPH; insn.num_src = 2; break;
                case 0x07: insn.op = RsxShaderOp::DP4; insn.num_src = 2; break;
                case 0x08: insn.op = RsxShaderOp::MIN; insn.num_src = 2; break;
                case 0x09: insn.op = RsxShaderOp::MAX; insn.num_src = 2; break;
                case 0x0A: insn.op = RsxShaderOp::SLT; insn.num_src = 2; break;
                case 0x0B: insn.op = RsxShaderOp::SGE; insn.num_src = 2; break;
                case 0x0C: insn.op = RsxShaderOp::SFL; insn.num_src = 0; break;
                case 0x0D: insn.op = RsxShaderOp::FLR; insn.num_src = 1; break;
                case 0x0E: insn.op = RsxShaderOp::FRC; insn.num_src = 1; break;
                case 0x0F: insn.op = RsxShaderOp::SEQ; insn.num_src = 2; break;
                case 0x10: insn.op = RsxShaderOp::SNE; insn.num_src = 2; break;
                case 0x11: insn.op = RsxShaderOp::STR; insn.num_src = 0; break;
                case 0x12: insn.op = RsxShaderOp::SGT; insn.num_src = 2; break;
                case 0x13: insn.op = RsxShaderOp::SLE; insn.num_src = 2; break;
                case 0x14: insn.op = RsxShaderOp::DST; insn.num_src = 2; break;
                case 0x15: insn.op = RsxShaderOp::SSG; insn.num_src = 1; break;
                case 0x16: insn.op = RsxShaderOp::SUB; insn.num_src = 2; break;
                case 0x17: insn.op = RsxShaderOp::ABS; insn.num_src = 1; break;
                default:   insn.op = RsxShaderOp::UNSUPPORTED; break;
            }
            ir.push_back(insn);
        }

        // 2. Dual-issue scalar slot
        if (sca_op != 0x00) {
            RsxShaderInsn insn;
            insn.raw_opcode = sca_op;
            insn.dst_index = dst_reg;
            insn.dst_is_output = dst_is_output;
            insn.writemask = (sca_mask == 0) ? 0x1u : sca_mask;
            insn.is_end = is_end;
            fill_sources(insn);

            switch (sca_op) {
                case 0x01: insn.op = RsxShaderOp::MOV; insn.num_src = 1; break;
                case 0x02: insn.op = RsxShaderOp::RCP; insn.num_src = 1; break;
                case 0x03: insn.op = RsxShaderOp::RSQ; insn.num_src = 1; break;
                case 0x04: insn.op = RsxShaderOp::EX2; insn.num_src = 1; break;
                case 0x05: insn.op = RsxShaderOp::LG2; insn.num_src = 1; break;
                case 0x06: insn.op = RsxShaderOp::LG2; insn.num_src = 1; break;
                case 0x07: insn.op = RsxShaderOp::EX2; insn.num_src = 1; break;
                case 0x08: insn.op = RsxShaderOp::SIN; insn.num_src = 1; break;
                case 0x09: insn.op = RsxShaderOp::COS; insn.num_src = 1; break;
                case 0x0A: insn.op = RsxShaderOp::LIT; insn.num_src = 1; break;
                case 0x0B: insn.op = RsxShaderOp::ABS; insn.num_src = 1; break;
                case 0x0C: insn.op = RsxShaderOp::SSG; insn.num_src = 1; break;
                case 0x0D: insn.op = RsxShaderOp::IF; insn.num_src = 1; break;
                case 0x0E: insn.op = RsxShaderOp::ELSE; insn.num_src = 0; break;
                case 0x0F: insn.op = RsxShaderOp::ENDIF; insn.num_src = 0; break;
                case 0x10: insn.op = RsxShaderOp::LOOP; insn.num_src = 1; break;
                case 0x11: insn.op = RsxShaderOp::ENDLOOP; insn.num_src = 0; break;
                case 0x12: insn.op = RsxShaderOp::BRK; insn.num_src = 0; break;
                case 0x13: insn.op = RsxShaderOp::RET; insn.num_src = 0; break;
                default:   insn.op = RsxShaderOp::UNSUPPORTED; break;
            }
            ir.push_back(insn);
        }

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

    auto decode_fp_src = [](uint32_t w, uint32_t default_idx, RsxSrcRegType default_type, RsxSrcOperand& out) {
        const uint32_t t = (w >> 0) & 0x3u;
        if (t == 0) out.type = default_type;
        else if (t == 1) out.type = RsxSrcRegType::Input;
        else if (t == 2) out.type = RsxSrcRegType::Const;
        else out.type = RsxSrcRegType::Temp;
        const uint32_t reg = (w >> 2) & 0x3Fu;
        out.index = (reg != 0) ? reg : default_idx;
        out.swizzle[0] = static_cast<uint8_t>((w >> 9) & 0x3u);
        out.swizzle[1] = static_cast<uint8_t>((w >> 11) & 0x3u);
        out.swizzle[2] = static_cast<uint8_t>((w >> 13) & 0x3u);
        out.swizzle[3] = static_cast<uint8_t>((w >> 15) & 0x3u);
        out.negate = ((w >> 17) & 1u) != 0u;
        out.abs_val = ((w >> 18) & 1u) != 0u;
    };

    std::vector<RsxShaderInsn> ir;
    for (size_t i = 0; i < words.size(); i += 4) {
        const uint32_t d0 = words[i + 0];
        const uint32_t d1 = words[i + 1];
        const uint32_t d2 = words[i + 2];
        const uint32_t d3 = words[i + 3];

        const uint32_t op = (d0 >> 24) & 0x3Fu;
        const bool is_end = (d0 & 1u) != 0u;

        RsxShaderInsn insn;
        insn.raw_opcode = op;
        insn.dst_index = (d0 >> 1) & 0x3Fu;
        insn.dst_is_output = (insn.dst_index == 0);
        insn.writemask = static_cast<uint8_t>((d0 >> 9) & 0xFu);
        if (insn.writemask == 0) insn.writemask = 0xFu;
        insn.saturate = ((d0 >> 13) & 1u) != 0u;
        insn.tex_unit = (d0 >> 17) & 0xFu;
        insn.is_end = is_end;

        decode_fp_src(d1, 0u, RsxSrcRegType::Input, insn.src[0]);
        decode_fp_src(d2, 0u, RsxSrcRegType::Temp, insn.src[1]);
        decode_fp_src(d3, 0u, RsxSrcRegType::Temp, insn.src[2]);

        switch (op) {
            case 0x00: insn.op = RsxShaderOp::NOP; insn.num_src = 0; break;
            case 0x01: insn.op = RsxShaderOp::MOV; insn.num_src = 1; break;
            case 0x02: insn.op = RsxShaderOp::MUL; insn.num_src = 2; break;
            case 0x03: insn.op = RsxShaderOp::ADD; insn.num_src = 2; break;
            case 0x04: insn.op = RsxShaderOp::MAD; insn.num_src = 3; break;
            case 0x05: insn.op = RsxShaderOp::DP3; insn.num_src = 2; break;
            case 0x06: insn.op = RsxShaderOp::DP4; insn.num_src = 2; break;
            case 0x07: insn.op = RsxShaderOp::DST; insn.num_src = 2; break;
            case 0x08: insn.op = RsxShaderOp::SUB; insn.num_src = 2; break;
            case 0x09: insn.op = RsxShaderOp::MIN; insn.num_src = 2; break;
            case 0x0A: insn.op = RsxShaderOp::MAX; insn.num_src = 2; break;
            case 0x0B: insn.op = RsxShaderOp::SLT; insn.num_src = 2; break;
            case 0x0C: insn.op = RsxShaderOp::SGE; insn.num_src = 2; break;
            case 0x0E: insn.op = RsxShaderOp::RCP; insn.num_src = 1; break;
            case 0x0F: insn.op = RsxShaderOp::RSQ; insn.num_src = 1; break;
            case 0x10: insn.op = RsxShaderOp::SEQ; insn.num_src = 2; break;
            case 0x11: insn.op = RsxShaderOp::SGT; insn.num_src = 2; break;
            case 0x12: insn.op = RsxShaderOp::SLE; insn.num_src = 2; break;
            case 0x13: insn.op = RsxShaderOp::SNE; insn.num_src = 2; break;
            case 0x14: insn.op = RsxShaderOp::SFL; insn.num_src = 0; break;
            case 0x15: insn.op = RsxShaderOp::STR; insn.num_src = 0; break;
            case 0x17: insn.op = RsxShaderOp::TEX; insn.num_src = 1; break;
            case 0x18: insn.op = RsxShaderOp::TXP; insn.num_src = 1; break;
            case 0x19: insn.op = RsxShaderOp::TXB; insn.num_src = 1; break;
            case 0x20: insn.op = RsxShaderOp::KIL; insn.num_src = 1; break;
            case 0x21: insn.op = RsxShaderOp::EX2; insn.num_src = 1; break;
            case 0x22: insn.op = RsxShaderOp::LG2; insn.num_src = 1; break;
            case 0x23: insn.op = RsxShaderOp::LIT; insn.num_src = 1; break;
            case 0x24: insn.op = RsxShaderOp::DDX; insn.num_src = 1; break;
            case 0x25: insn.op = RsxShaderOp::FLR; insn.num_src = 1; break;
            case 0x26: insn.op = RsxShaderOp::FRC; insn.num_src = 1; break;
            case 0x27: insn.op = RsxShaderOp::DDY; insn.num_src = 1; break;
            case 0x28: insn.op = RsxShaderOp::RSQ; insn.num_src = 1; break;
            case 0x29: insn.op = RsxShaderOp::TXL; insn.num_src = 1; break;
            case 0x2A: insn.op = RsxShaderOp::LRP; insn.num_src = 3; break;
            case 0x2B: insn.op = RsxShaderOp::POW; insn.num_src = 2; break;
            case 0x2C: insn.op = RsxShaderOp::COS; insn.num_src = 1; break;
            case 0x2D: insn.op = RsxShaderOp::SIN; insn.num_src = 1; break;
            case 0x2E: insn.op = RsxShaderOp::PK4UB; insn.num_src = 1; break;
            case 0x2F: insn.op = RsxShaderOp::UP4UB; insn.num_src = 1; break;
            case 0x30: insn.op = RsxShaderOp::DPH; insn.num_src = 2; break;
            case 0x31: insn.op = RsxShaderOp::NRM; insn.num_src = 1; break;
            case 0x32: insn.op = RsxShaderOp::ABS; insn.num_src = 1; break;
            case 0x33: insn.op = RsxShaderOp::SSG; insn.num_src = 1; break;
            case 0x34: insn.op = RsxShaderOp::IF; insn.num_src = 1; break;
            case 0x35: insn.op = RsxShaderOp::ELSE; insn.num_src = 0; break;
            case 0x36: insn.op = RsxShaderOp::ENDIF; insn.num_src = 0; break;
            case 0x37: insn.op = RsxShaderOp::LOOP; insn.num_src = 1; break;
            case 0x38: insn.op = RsxShaderOp::ENDLOOP; insn.num_src = 0; break;
            case 0x39: insn.op = RsxShaderOp::REP; insn.num_src = 1; break;
            case 0x3A: insn.op = RsxShaderOp::ENDREP; insn.num_src = 0; break;
            case 0x3B: insn.op = RsxShaderOp::BRK; insn.num_src = 0; break;
            case 0x3C: insn.op = RsxShaderOp::CONT; insn.num_src = 0; break;
            case 0x3D: insn.op = RsxShaderOp::RET; insn.num_src = 0; break;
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
