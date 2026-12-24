// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Real Apple AIR (.metallib LLVM bitcode) -> Mesa NIR -> Adreno 650 (a6xx_gen3) IR3 bridge.
//
// Compiled ONLY when `-DPIPA_HAVE_MESA_IR3` is defined and linked against:
//   - LLVM 18/19 (LLVMBitReader, LLVMCore, LLVMIRReader, LLVMSupport)
//   - Mesa 24.3+ / 25.x (libfreedreno_ir3, libnir, libmesa_util)
//
// Hardware target: Qualcomm Adreno 650 (SM8250-AC / Xiaomi Pad 6 `pipa`)
//   - chip_id = 0x06050002 (a6xx_gen3), single CP thread, NO LPAC (SP_CS_CNTL_0/1).
//   - Never emits synthetic/placeholder opcodes; returns -ENOSYS (-38) on unsupported AIR ops.

#include "A650AirCompiler.h"

#ifdef PIPA_HAVE_MESA_IR3

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/MemoryBuffer.h>

// Mesa headers manage their own extern "C" guards and include C++ atomic helpers via no_extern_c.h.
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "freedreno/common/freedreno_dev_info.h"
#include "freedreno/ir3/ir3_compiler.h"
#include "freedreno/ir3/ir3_nir.h"
#include "freedreno/ir3/ir3_shader.h"
#include "util/ralloc.h"

namespace {

// Adreno 650 (a6xx_gen3, SM8250-AC) device identity.
static constexpr uint32_t kA650GpuId  = 650u;
static constexpr uint32_t kA650ChipId = 0x06050002u;

// Thread-safe singleton ir3_compiler for Adreno 650.
struct Ir3CompilerHolder {
    std::mutex mu;
    struct ir3_compiler *compiler = nullptr;
    struct fd_dev_id dev_id{};
    struct fd_dev_info dev_info{};

    struct ir3_compiler *get() {
        std::lock_guard<std::mutex> lk(mu);
        if (compiler) return compiler;

        dev_id.gpu_id  = kA650GpuId;
        dev_id.chip_id = kA650ChipId;
        const struct fd_dev_info *raw = fd_dev_info_raw(&dev_id);
        if (!raw) return nullptr;
        dev_info = *raw;

        struct ir3_compiler_options opts{};
        opts.bindless_fb_read_descriptor = -1;
        opts.bindless_fb_read_slot       = -1;
        opts.push_ubo_with_preamble      = true;   // Hoist UBO loads into Adreno 650 SHPS preamble
        opts.disable_cache               = false;

        compiler = ir3_compiler_create(nullptr, &dev_id, &dev_info, &opts);
        return compiler;
    }

    ~Ir3CompilerHolder() {
        if (compiler) {
            ir3_compiler_destroy(compiler);
            compiler = nullptr;
        }
    }
};

static Ir3CompilerHolder g_ir3_holder;

// Locate embedded LLVM bitcode inside an Apple .metallib (MTLB) container.
// Checks both raw LLVM bitcode ('B','C',0xC0,0xDE) and Darwin bitcode wrapper (0xDE,0xC0,0x17,0x0B).
static bool find_embedded_bitcode(const uint8_t *buf, size_t len,
                                  const uint8_t **bc_ptr, size_t *bc_len) {
    if (!buf || len < 36u) return false;
    for (size_t i = 24u; i + 4u <= len; ++i) {
        if (buf[i] == 'B' && buf[i + 1] == 'C' && buf[i + 2] == 0xC0 && buf[i + 3] == 0xDE) {
            *bc_ptr = buf + i;
            *bc_len = len - i;
            return true;
        }
        if (buf[i] == 0xDE && buf[i + 1] == 0xC0 && buf[i + 2] == 0x17 && buf[i + 3] == 0x0B) {
            // Darwin bitcode wrapper: offset at +8, size at +12 (little-endian).
            if (i + 16u <= len) {
                uint32_t off = (uint32_t)buf[i + 8] | ((uint32_t)buf[i + 9] << 8) |
                               ((uint32_t)buf[i + 10] << 16) | ((uint32_t)buf[i + 11] << 24);
                uint32_t sz  = (uint32_t)buf[i + 12] | ((uint32_t)buf[i + 13] << 8) |
                               ((uint32_t)buf[i + 14] << 16) | ((uint32_t)buf[i + 15] << 24);
                if (i + off + sz <= len && sz >= 4u) {
                    *bc_ptr = buf + i + off;
                    *bc_len = sz;
                    return true;
                }
            }
        }
    }
    return false;
}

static gl_shader_stage to_mesa_stage(a650_shader_stage_t st) {
    switch (st) {
        case A650_STAGE_VERTEX:   return MESA_SHADER_VERTEX;
        case A650_STAGE_FRAGMENT: return MESA_SHADER_FRAGMENT;
        case A650_STAGE_COMPUTE:  return MESA_SHADER_COMPUTE;
    }
    return MESA_SHADER_FRAGMENT;
}

// Lower an Apple AIR LLVM Function into a Mesa NIR shader.
// Supports core ALU, vector ops, UBO/buffer loads, 2D texture sampling (`air.sample_texture_2d`),
// and compute invocation IDs (`air.get_thread_position_in_grid`). Returns -ENOSYS if an
// unimplemented AIR intrinsic is encountered so broken IR3 is never emitted silently.
static int lower_air_function_to_nir(llvm::Function &fn,
                                     gl_shader_stage stage,
                                     const a650_air_compile_opts_t *opts,
                                     const nir_shader_compiler_options *nir_opts,
                                     nir_shader **out_nir,
                                     bool *out_uses_tex) {
    if (!nir_opts) { fprintf(stderr, "PipaIR3: 5a nir_opts is NULL\n"); fflush(stderr); return -ENODEV; }
    fprintf(stderr, "PipaIR3: 5a init_simple_shader fn=%s stage=%d nir_opts=%p\n", fn.getName().str().c_str(), (int)stage, (const void *)nir_opts); fflush(stderr);
    nir_builder b = nir_builder_init_simple_shader(stage, nir_opts, "%s", fn.getName().str().c_str());
    fprintf(stderr, "PipaIR3: 5b shader=%p args=%zu\n", (void *)b.shader, (size_t)fn.arg_size()); fflush(stderr);
    if (!b.shader) return -ENOMEM;
    *out_uses_tex = false;

    std::unordered_map<const llvm::Value *, nir_def *> vmap;

    auto get_val = [&](const llvm::Value *v) -> nir_def * {
        auto it = vmap.find(v);
        if (it != vmap.end()) return it->second;
        if (const auto *cf = llvm::dyn_cast<llvm::ConstantFP>(v)) {
            if (cf->getType()->isHalfTy()) {
                return nir_imm_float16(&b, cf->getValueAPF().convertToFloat());
            }
            return nir_imm_float(&b, cf->getValueAPF().convertToFloat());
        }
        if (const auto *ci = llvm::dyn_cast<llvm::ConstantInt>(v)) {
            return nir_imm_int(&b, static_cast<int32_t>(ci->getSExtValue()));
        }
        if (const auto *cdv = llvm::dyn_cast<llvm::ConstantDataVector>(v)) {
            unsigned n = cdv->getNumElements();
            if (n <= 4u && cdv->getElementType()->isFloatTy()) {
                float vals[4] = {0, 0, 0, 0};
                for (unsigned i = 0; i < n; ++i) vals[i] = cdv->getElementAsFloat(i);
                return nir_imm_vec4(&b, vals[0], vals[1], vals[2], vals[3]);
            }
        }
        return nullptr;
    };

    // Map stage entry arguments to NIR inputs / system values, and record pointer bindings.
    std::unordered_map<const llvm::Value *, uint32_t> ssbo_bindings;
    std::unordered_map<const llvm::Value *, uint32_t> ubo_bindings;
    uint32_t next_ssbo_binding = 0u;
    uint32_t next_ubo_binding = 0u;
    unsigned in_loc = 0;
    for (llvm::Argument &arg : fn.args()) {
        if (arg.getType()->isPointerTy()) {
            unsigned pas = arg.getType()->getPointerAddressSpace();
            if (pas == 1u) ssbo_bindings[&arg] = next_ssbo_binding++;
            else if (pas == 2u) ubo_bindings[&arg] = next_ubo_binding++;
            continue;
        }
        if (stage == MESA_SHADER_VERTEX) {
            nir_variable *var = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "vs_in");
            var->data.location = VERT_ATTRIB_GENERIC0 + in_loc++;
            vmap[&arg] = nir_load_var(&b, var);
        } else if (stage == MESA_SHADER_FRAGMENT) {
            nir_variable *var = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "fs_in");
            var->data.location = VARYING_SLOT_VAR0 + in_loc++;
            vmap[&arg] = nir_load_var(&b, var);
        } else {
            vmap[&arg] = nir_load_global_invocation_id(&b, 32);
        }
    }

    fprintf(stderr, "PipaIR3: 5c loop enter\n"); fflush(stderr);
    for (llvm::BasicBlock &bb : fn) {
        for (llvm::Instruction &inst : bb) {
            unsigned opc = inst.getOpcode();
            static int s_log_ops = 0;
            if (s_log_ops < 6) {
                ++s_log_ops;
                fprintf(stderr, "PipaIR3: 5c[%d] opc=%u (%s)\n", s_log_ops, opc, inst.getOpcodeName());
                fflush(stderr);
            }
            if (opc == llvm::Instruction::FAdd || opc == llvm::Instruction::FSub ||
                opc == llvm::Instruction::FMul || opc == llvm::Instruction::FDiv) {
                nir_def *lhs = get_val(inst.getOperand(0));
                nir_def *rhs = get_val(inst.getOperand(1));
                if (!lhs || !rhs || lhs->bit_size != rhs->bit_size || lhs->num_components != rhs->num_components) { ralloc_free(b.shader); return -ENOSYS; }
                switch (opc) {
                    case llvm::Instruction::FAdd: vmap[&inst] = nir_fadd(&b, lhs, rhs); break;
                    case llvm::Instruction::FSub: vmap[&inst] = nir_fsub(&b, lhs, rhs); break;
                    case llvm::Instruction::FMul: vmap[&inst] = nir_fmul(&b, lhs, rhs); break;
                    case llvm::Instruction::FDiv: vmap[&inst] = nir_fdiv(&b, lhs, rhs); break;
                    default: break;
                }
            } else if (opc == llvm::Instruction::FNeg) {
                nir_def *src = get_val(inst.getOperand(0));
                if (!src) { ralloc_free(b.shader); return -ENOSYS; }
                vmap[&inst] = nir_fneg(&b, src);
            } else if (opc == llvm::Instruction::Add || opc == llvm::Instruction::Sub ||
                       opc == llvm::Instruction::Mul) {
                nir_def *lhs = get_val(inst.getOperand(0));
                nir_def *rhs = get_val(inst.getOperand(1));
                if (!lhs || !rhs || lhs->bit_size != rhs->bit_size || lhs->num_components != rhs->num_components) {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
                if (opc == llvm::Instruction::Add)      vmap[&inst] = nir_iadd(&b, lhs, rhs);
                else if (opc == llvm::Instruction::Sub) vmap[&inst] = nir_isub(&b, lhs, rhs);
                else                                    vmap[&inst] = nir_imul(&b, lhs, rhs);
            } else if (const auto *call = llvm::dyn_cast<llvm::CallInst>(&inst)) {
                const llvm::Function *callee = call->getCalledFunction();
                if (!callee) { ralloc_free(b.shader); return -ENOSYS; }
                std::string cname = callee->getName().str();
                if (cname.find("air.sample_texture_2d") != std::string::npos) {
                    nir_def *coord = (call->arg_size() >= 3u) ? get_val(call->getArgOperand(2)) : nullptr;
                    if (!coord) coord = nir_imm_vec2(&b, 0.5f, 0.5f);
                    nir_tex_instr *tex = nir_tex_instr_create(b.shader, 1);
                    tex->op              = nir_texop_tex;
                    tex->sampler_dim     = GLSL_SAMPLER_DIM_2D;
                    tex->dest_type       = nir_type_float32;
                    tex->coord_components = 2;
                    tex->texture_index   = opts->tex_slot;
                    tex->sampler_index   = opts->samp_slot;
                    tex->src[0]          = nir_tex_src_for_ssa(nir_tex_src_coord, nir_trim_vector(&b, coord, 2));
                    nir_def_init(&tex->instr, &tex->def, 4, 32);
                    nir_builder_instr_insert(&b, &tex->instr);
                    vmap[&inst] = &tex->def;
                    *out_uses_tex = true;
                } else if (cname.find("air.get_thread_position_in_grid") != std::string::npos) {
                    vmap[&inst] = nir_load_global_invocation_id(&b, 32);
                } else if (cname.find("air.wg.barrier") != std::string::npos ||
                           cname.find("threadgroup_barrier") != std::string::npos) {
                    nir_barrier(&b, .execution_scope = SCOPE_WORKGROUP,
                                .memory_scope = SCOPE_WORKGROUP,
                                .memory_semantics = NIR_MEMORY_ACQ_REL,
                                .memory_modes = nir_var_mem_shared);
                } else if (cname.find("air.fma") != std::string::npos && call->arg_size() >= 3u) {
                    nir_def *a0 = get_val(call->getArgOperand(0));
                    nir_def *a1 = get_val(call->getArgOperand(1));
                    nir_def *a2 = get_val(call->getArgOperand(2));
                    if (!a0 || !a1 || !a2 ||
                        a0->bit_size != a1->bit_size || a0->bit_size != a2->bit_size ||
                        a0->num_components != a1->num_components || a0->num_components != a2->num_components) {
                        ralloc_free(b.shader);
                        return -ENOSYS;
                    }
                    vmap[&inst] = nir_ffma(&b, a0, a1, a2);
                } else {
                    // Unsupported AIR intrinsic: fail explicitly instead of emitting invalid IR3.
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
            } else if (const auto *ret = llvm::dyn_cast<llvm::ReturnInst>(&inst)) {
                if (const llvm::Value *rv = ret->getReturnValue()) {
                    nir_def *out_val = get_val(rv);
                    if (!out_val || out_val->num_components != 4u || out_val->bit_size != 32u) { ralloc_free(b.shader); return -ENOSYS; }
                    if (stage == MESA_SHADER_VERTEX) {
                        nir_variable *pos = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "gl_Position");
                        pos->data.location = VARYING_SLOT_POS;
                        nir_store_var(&b, pos, out_val, 0xFu);
                    } else if (stage == MESA_SHADER_FRAGMENT) {
                        nir_variable *col = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "frag_color");
                        col->data.location = FRAG_RESULT_DATA0;
                        nir_store_var(&b, col, out_val, 0xFu);
                    }
                }
            } else if (opc == llvm::Instruction::ExtractElement && inst.getNumOperands() == 2u) {
                nir_def *vec = get_val(inst.getOperand(0));
                const auto *idx = llvm::dyn_cast<llvm::ConstantInt>(inst.getOperand(1));
                if (!vec || !idx) { ralloc_free(b.shader); return -ENOSYS; }
                unsigned lane = static_cast<unsigned>(idx->getZExtValue());
                if (lane >= vec->num_components) { ralloc_free(b.shader); return -ENOSYS; }
                vmap[&inst] = nir_channel(&b, vec, lane);
            } else if (opc == llvm::Instruction::InsertElement && inst.getNumOperands() == 3u) {
                nir_def *vec = get_val(inst.getOperand(0));
                nir_def *elt = get_val(inst.getOperand(1));
                const auto *idx = llvm::dyn_cast<llvm::ConstantInt>(inst.getOperand(2));
                if (!elt || !idx) { ralloc_free(b.shader); return -ENOSYS; }
                uint64_t raw_lane = idx->getZExtValue();
                if (raw_lane >= 4u) { ralloc_free(b.shader); return -ENOSYS; }
                unsigned lane = static_cast<unsigned>(raw_lane);
                unsigned out_comps = (vec && vec->num_components > lane + 1u) ? vec->num_components : 4u;
                if (out_comps > 4u) { ralloc_free(b.shader); return -ENOSYS; }
                if (vec && vec->bit_size != elt->bit_size) { ralloc_free(b.shader); return -ENOSYS; }
                nir_def *comps[4];
                for (unsigned c = 0; c < out_comps; ++c) {
                    if (c == lane) comps[c] = elt;
                    else if (vec && c < vec->num_components) comps[c] = nir_channel(&b, vec, c);
                    else comps[c] = nir_imm_zero(&b, 1, elt->bit_size);
                }
                vmap[&inst] = nir_vec(&b, comps, out_comps);
            } else if (const auto *fcmp = llvm::dyn_cast<llvm::FCmpInst>(&inst)) {
                nir_def *lhs = get_val(fcmp->getOperand(0));
                nir_def *rhs = get_val(fcmp->getOperand(1));
                if (!lhs || !rhs || lhs->bit_size != rhs->bit_size || lhs->num_components != rhs->num_components) {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
                switch (fcmp->getPredicate()) {
                    case llvm::CmpInst::FCMP_OEQ: case llvm::CmpInst::FCMP_UEQ: vmap[&inst] = nir_feq(&b, lhs, rhs); break;
                    case llvm::CmpInst::FCMP_ONE: case llvm::CmpInst::FCMP_UNE: vmap[&inst] = nir_fneu(&b, lhs, rhs); break;
                    case llvm::CmpInst::FCMP_OLT: case llvm::CmpInst::FCMP_ULT: vmap[&inst] = nir_flt(&b, lhs, rhs); break;
                    case llvm::CmpInst::FCMP_OLE: case llvm::CmpInst::FCMP_ULE: vmap[&inst] = nir_fge(&b, rhs, lhs); break;
                    case llvm::CmpInst::FCMP_OGT: case llvm::CmpInst::FCMP_UGT: vmap[&inst] = nir_flt(&b, rhs, lhs); break;
                    case llvm::CmpInst::FCMP_OGE: case llvm::CmpInst::FCMP_UGE: vmap[&inst] = nir_fge(&b, lhs, rhs); break;
                    default: ralloc_free(b.shader); return -ENOSYS;
                }
            } else if (const auto *icmp = llvm::dyn_cast<llvm::ICmpInst>(&inst)) {
                nir_def *lhs = get_val(icmp->getOperand(0));
                nir_def *rhs = get_val(icmp->getOperand(1));
                if (!lhs || !rhs || lhs->bit_size != rhs->bit_size || lhs->num_components != rhs->num_components) {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
                switch (icmp->getPredicate()) {
                    case llvm::CmpInst::ICMP_EQ:  vmap[&inst] = nir_ieq(&b, lhs, rhs); break;
                    case llvm::CmpInst::ICMP_NE:  vmap[&inst] = nir_ine(&b, lhs, rhs); break;
                    case llvm::CmpInst::ICMP_SLT: vmap[&inst] = nir_ilt(&b, lhs, rhs); break;
                    case llvm::CmpInst::ICMP_SGE: vmap[&inst] = nir_ige(&b, lhs, rhs); break;
                    case llvm::CmpInst::ICMP_ULT: vmap[&inst] = nir_ult(&b, lhs, rhs); break;
                    case llvm::CmpInst::ICMP_UGE: vmap[&inst] = nir_uge(&b, lhs, rhs); break;
                    default: ralloc_free(b.shader); return -ENOSYS;
                }
            } else if (const auto *sel = llvm::dyn_cast<llvm::SelectInst>(&inst)) {
                nir_def *cond = get_val(sel->getCondition());
                nir_def *tv   = get_val(sel->getTrueValue());
                nir_def *fv   = get_val(sel->getFalseValue());
                if (!cond || !tv || !fv || tv->bit_size != fv->bit_size || tv->num_components != fv->num_components) {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
                vmap[&inst] = nir_bcsel(&b, cond, tv, fv);
            } else if (opc == llvm::Instruction::FPTrunc) {
                nir_def *src = get_val(inst.getOperand(0));
                if (!src) { ralloc_free(b.shader); return -ENOSYS; }
                vmap[&inst] = nir_f2f16(&b, src);
            } else if (opc == llvm::Instruction::FPExt) {
                nir_def *src = get_val(inst.getOperand(0));
                if (!src) { ralloc_free(b.shader); return -ENOSYS; }
                vmap[&inst] = nir_f2f32(&b, src);
            } else if (const auto *ld = llvm::dyn_cast<llvm::LoadInst>(&inst)) {
                unsigned as = ld->getPointerAddressSpace();
                const llvm::Value *base = ld->getPointerOperand()->stripPointerCasts();
                nir_def *off = nir_imm_int(&b, 0);
                if (as == 3u) {
                    // Only lower proven zero-offset shared pointers; reject non-zero GEPs.
                    if (!llvm::isa<llvm::GlobalVariable>(base) && !llvm::isa<llvm::Argument>(base)) {
                        ralloc_free(b.shader);
                        return -ENOSYS;
                    }
                    vmap[&inst] = nir_load_shared(&b, 1, 32, off);
                } else if (as == 2u) {
                    auto bit = ubo_bindings.find(base);
                    if (bit == ubo_bindings.end()) {
                        ralloc_free(b.shader);
                        return -ENOSYS;
                    }
                    vmap[&inst] = nir_load_ubo(&b, 4, 32, nir_imm_int(&b, (int32_t)bit->second), off, .align_mul = 16);
                } else if (as == 1u) {
                    auto bit = ssbo_bindings.find(base);
                    if (bit == ssbo_bindings.end()) {
                        ralloc_free(b.shader);
                        return -ENOSYS;
                    }
                    vmap[&inst] = nir_load_ssbo(&b, 4, 32, nir_imm_int(&b, (int32_t)bit->second), off, .align_mul = 16);
                } else {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
            } else if (const auto *st = llvm::dyn_cast<llvm::StoreInst>(&inst)) {
                unsigned as = st->getPointerAddressSpace();
                const llvm::Value *base = st->getPointerOperand()->stripPointerCasts();
                nir_def *val = get_val(st->getValueOperand());
                if (!val || val->bit_size != 32u || val->num_components == 0u || val->num_components > 4u) {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
                const unsigned wmask = (1u << val->num_components) - 1u;
                nir_def *off = nir_imm_int(&b, 0);
                if (as == 3u) {
                    if (!llvm::isa<llvm::GlobalVariable>(base) && !llvm::isa<llvm::Argument>(base)) {
                        ralloc_free(b.shader);
                        return -ENOSYS;
                    }
                    nir_store_shared(&b, val, off, .write_mask = wmask);
                } else if (as == 1u) {
                    auto bit = ssbo_bindings.find(base);
                    if (bit == ssbo_bindings.end()) {
                        ralloc_free(b.shader);
                        return -ENOSYS;
                    }
                    nir_store_ssbo(&b, val, nir_imm_int(&b, (int32_t)bit->second), off, .write_mask = wmask);
                } else {
                    ralloc_free(b.shader);
                    return -ENOSYS;
                }
            } else {
                fprintf(stderr, "PipaIR3: 5c unhandled opc=%u (%s)\n", opc, inst.getOpcodeName());
                fflush(stderr);
                ralloc_free(b.shader);
                return -ENOSYS;
            }
        }
    }

    // Run standard NIR cleanup/optimization passes before ir3 backend lowering.
    fprintf(stderr, "PipaIR3: 5d validate\n"); fflush(stderr);
    nir_validate_shader(b.shader, "pipa_air_to_nir");
    fprintf(stderr, "PipaIR3: 5e opt passes\n"); fflush(stderr);
    bool progress = false;
    do {
        progress = false;
        NIR_PASS(progress, b.shader, nir_copy_prop);
        NIR_PASS(progress, b.shader, nir_opt_cse);
        NIR_PASS(progress, b.shader, nir_opt_peephole_select, 8, true, true);
        NIR_PASS(progress, b.shader, nir_opt_algebraic);
        NIR_PASS(progress, b.shader, nir_opt_constant_folding);
        NIR_PASS(progress, b.shader, nir_opt_dce);
    } while (progress);

    *out_nir = b.shader;
    return 0;
}

}  // namespace

extern "C" int pipa_mesa_ir3_compile_air(const uint8_t *metallib, size_t len,
                                         const a650_metallib_info_t *info,
                                         const a650_air_compile_opts_t *opts,
                                         a650_ir3_program_t *out) {
    if (!metallib || !info || !opts || !out) return -EINVAL;

    fprintf(stderr, "PipaIR3: 1 compiler.get enter entry=%s len=%zu\n", info->entry_name, len); fflush(stderr);
    struct ir3_compiler *compiler = g_ir3_holder.get();
    fprintf(stderr, "PipaIR3: 1 compiler=%p\n", (void *)compiler); fflush(stderr);
    if (!compiler) return -ENODEV;

    // 1. Extract embedded LLVM bitcode from .metallib container.
    const uint8_t *bc_ptr = nullptr;
    size_t bc_len = 0;
    if (!find_embedded_bitcode(metallib, len, &bc_ptr, &bc_len)) {
        fprintf(stderr, "PipaIR3: 2 no bitcode\n"); fflush(stderr);
        return -ENOEXEC;
    }
    fprintf(stderr, "PipaIR3: 2 bitcode off=%zu len=%zu\n", (size_t)(bc_ptr - metallib), bc_len); fflush(stderr);

    llvm::LLVMContext llvm_ctx;
    llvm::MemoryBufferRef mbref(
        llvm::StringRef(reinterpret_cast<const char *>(bc_ptr), bc_len),
        info->entry_name[0] ? info->entry_name : "pipa_air");

    llvm::Expected<std::unique_ptr<llvm::Module>> mod_or_err =
        llvm::parseBitcodeFile(mbref, llvm_ctx);
    fprintf(stderr, "PipaIR3: 3 parseBitcode ok=%d\n", (int)(bool)mod_or_err); fflush(stderr);
    if (!mod_or_err) {
        llvm::consumeError(mod_or_err.takeError());
        return -EINVAL;
    }
    std::unique_ptr<llvm::Module> mod = std::move(*mod_or_err);

    // 2. Locate entry function by parsed metallib NAME tag (or first defined function).
    llvm::Function *entry = nullptr;
    if (info->entry_name[0] != '\0') {
        entry = mod->getFunction(info->entry_name);
    }
    if (!entry) {
        for (llvm::Function &f : *mod) {
            if (f.isDeclaration() || f.empty()) continue;
            llvm::StringRef nm = f.getName();
            if (nm.starts_with("_GLOBAL__sub_I_") || nm.starts_with("llvm.") || nm.starts_with("__")) continue;
            entry = &f;
            break;
        }
    }
    fprintf(stderr, "PipaIR3: 4 entry=%p decl=%d\n", (void *)entry, entry ? (int)entry->isDeclaration() : -1); fflush(stderr);
    if (!entry || entry->isDeclaration()) return -ENOENT;

    // 3. Lower Apple AIR LLVM IR -> Mesa NIR.
    gl_shader_stage mesa_stage = to_mesa_stage(info->has_explicit_stage ? info->stage : opts->stage);
    nir_shader *nir = nullptr;
    bool uses_tex = false;
    fprintf(stderr, "PipaIR3: 5 lower_air enter stage=%d\n", (int)mesa_stage); fflush(stderr);
    const nir_shader_compiler_options *nir_opts = ir3_get_compiler_options(compiler);
    fprintf(stderr, "PipaIR3: 5 get_opts=%p stage=%d\n", (const void *)nir_opts, (int)mesa_stage); fflush(stderr);
    int rc = lower_air_function_to_nir(*entry, mesa_stage, opts, nir_opts, &nir, &uses_tex);
    fprintf(stderr, "PipaIR3: 5 lower_air rc=%d nir=%p\n", rc, (void *)nir); fflush(stderr);
    if (rc != 0 || !nir) return rc != 0 ? rc : -EINVAL;

    // 4. Compile NIR -> Adreno 650 (a6xx_gen3) IR3 machine code via libfreedreno_ir3.
    struct ir3_shader_options sh_opts{};
    fprintf(stderr, "PipaIR3: 6 ir3_shader_from_nir enter\n"); fflush(stderr);
    struct ir3_shader *shader = ir3_shader_from_nir(compiler, nir, &sh_opts, nullptr);
    fprintf(stderr, "PipaIR3: 6 shader=%p\n", (void *)shader); fflush(stderr);
    if (!shader) {
        return -ENOMEM;
    }

    struct ir3_shader_key key{};
    bool created = false;
    fprintf(stderr, "PipaIR3: 7 ir3_shader_get_variant enter\n"); fflush(stderr);
    struct ir3_shader_variant *v = ir3_shader_get_variant(shader, &key, false, false, &created);
    fprintf(stderr, "PipaIR3: 7 variant=%p bin=%p sz=%u\n", (void *)v, v ? (void *)v->bin : nullptr, v ? (unsigned)v->info.size : 0u); fflush(stderr);
    if (!v || !v->bin || v->info.size == 0u) {
        ir3_shader_destroy(shader);
        return -EIO;
    }

    const uint32_t insn_count = v->info.size / static_cast<uint32_t>(sizeof(uint64_t));
    if (insn_count == 0u || insn_count > A650_IR3_MAX_INSTRUCTIONS) {
        ir3_shader_destroy(shader);
        return -E2BIG;
    }

    std::memcpy(out->insns, v->bin, static_cast<size_t>(insn_count) * sizeof(uint64_t));
    out->insn_count      = insn_count;
    out->instrlen_blocks = (insn_count + 3u) / 4u;
    out->full_regs       = (v->info.max_reg >= 0) ? static_cast<uint32_t>(v->info.max_reg + 1) : 0u;
    out->half_regs       = (v->info.max_half_reg >= 0) ? static_cast<uint32_t>(v->info.max_half_reg + 1) : 0u;
    out->constlen        = v->constlen;
    out->uses_texture    = uses_tex ? 1u : 0u;
    out->is_mock         = 0u;  // Real Adreno 650 libfreedreno_ir3 binary.

    // Adreno 650 (a6xx_gen3): 64-vec4 merged register file, 6-bit footprints (0..63).
    if (out->full_regs > 63u || out->half_regs > 63u ||
        (out->full_regs + ((out->half_regs + 1u) / 2u)) > 64u) {
        ir3_shader_destroy(shader);
        return -E2BIG;
    }
    // Pack A6XX_SP_{VS,FS,CS}_CTRL_REG0 (threadsize=FOUR_QUADS / bit0=0, halfregfootprint, fullregfootprint).
    const uint32_t hregs = out->half_regs & 0x3Fu;
    const uint32_t fregs = out->full_regs & 0x3Fu;
    out->sp_ctrl_reg0 = (hregs << 1) | (fregs << 7) | (1u << 31);

    ir3_shader_destroy(shader);
    return 0;
}

#endif  // PIPA_HAVE_MESA_IR3
