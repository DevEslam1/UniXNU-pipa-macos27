// SPDX-License-Identifier: MIT
// LLVM IR specialization pass for Apple AIR function constants prior to Mesa NIR -> Adreno 650 IR3.
// Replaces `air.function_constant` intrinsics and `metal.function_constant` globals with exact
// LLVM constants from `a650_fn_const_set_t`, then folds trivial conditional branches.
#include "A650AirSpecialize.hpp"

#ifdef PIPA_HAVE_MESA_IR3

#include <cstring>
#include <vector>

#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/Type.h>

namespace pipa {
namespace {

static llvm::Constant *materialize_constant(llvm::Type *ty, const a650_fn_const_t &fc) {
    if (!ty) return nullptr;
    if (ty->isIntegerTy(1)) {
        return llvm::ConstantInt::get(ty, fc.value[0] ? 1u : 0u);
    }
    if (ty->isIntegerTy(8)) {
        return llvm::ConstantInt::get(ty, fc.value[0]);
    }
    if (ty->isIntegerTy(16)) {
        uint16_t v = 0;
        std::memcpy(&v, fc.value, sizeof(v));
        return llvm::ConstantInt::get(ty, v);
    }
    if (ty->isIntegerTy(32)) {
        uint32_t v = 0;
        std::memcpy(&v, fc.value, sizeof(v));
        return llvm::ConstantInt::get(ty, v);
    }
    if (ty->isFloatTy()) {
        float v = 0.0f;
        std::memcpy(&v, fc.value, sizeof(v));
        return llvm::ConstantFP::get(ty, v);
    }
    if (ty->isHalfTy()) {
        uint16_t raw = 0;
        std::memcpy(&raw, fc.value, sizeof(raw));
        llvm::APInt bits(16, raw);
        return llvm::ConstantFP::get(ty->getContext(), llvm::APFloat(llvm::APFloat::IEEEhalf(), bits));
    }
    if (auto *vty = llvm::dyn_cast<llvm::FixedVectorType>(ty)) {
        unsigned n = vty->getNumElements();
        llvm::Type *elem = vty->getElementType();
        if (elem->isFloatTy() && fc.byte_len <= A650_FN_CONST_MAX_BYTES && n <= fc.byte_len / 4u) {
            std::vector<llvm::Constant *> elems;
            elems.reserve(n);
            for (unsigned i = 0; i < n; ++i) {
                float f = 0.0f;
                std::memcpy(&f, fc.value + i * 4u, sizeof(f));
                elems.push_back(llvm::ConstantFP::get(elem, f));
            }
            return llvm::ConstantVector::get(elems);
        }
        if (elem->isIntegerTy(32) && fc.byte_len <= A650_FN_CONST_MAX_BYTES && n <= fc.byte_len / 4u) {
            std::vector<llvm::Constant *> elems;
            elems.reserve(n);
            for (unsigned i = 0; i < n; ++i) {
                uint32_t u = 0;
                std::memcpy(&u, fc.value + i * 4u, sizeof(u));
                elems.push_back(llvm::ConstantInt::get(elem, u));
            }
            return llvm::ConstantVector::get(elems);
        }
    }
    return nullptr;
}

static const a650_fn_const_t *match_global_const(const llvm::GlobalVariable &gv,
                                                 const a650_fn_const_set_t *consts) {
    // 1. Direct name match (Apple AIR emits named globals for `constant T name [[function_constant(N)]]`)
    if (auto *by_name = a650_fn_const_find_name(consts, gv.getName().str().c_str())) {
        return by_name;
    }
    // 2. Check `!air.function_constant` metadata for numeric index
    if (llvm::MDNode *md = gv.getMetadata("air.function_constant")) {
        if (md->getNumOperands() >= 1) {
            if (auto *cm = llvm::dyn_cast<llvm::ConstantAsMetadata>(md->getOperand(0))) {
                if (auto *ci = llvm::dyn_cast<llvm::ConstantInt>(cm->getValue())) {
                    return a650_fn_const_find_index(consts, static_cast<uint16_t>(ci->getZExtValue()));
                }
            }
        }
    }
    return nullptr;
}

} // namespace

int specialize_air_module_constants(llvm::Module &mod,
                                    const a650_fn_const_set_t *consts,
                                    AirSpecializeStats *stats_out) {
    AirSpecializeStats stats{};
    if (!consts || consts->count == 0u) {
        if (stats_out) *stats_out = stats;
        return 0;
    }

    // Pass 1: Specialize function-constant GlobalVariables
    for (llvm::GlobalVariable &gv : mod.globals()) {
        const a650_fn_const_t *fc = match_global_const(gv, consts);
        if (!fc) continue;
        llvm::Constant *val = materialize_constant(gv.getValueType(), *fc);
        if (!val) continue;

        std::vector<llvm::LoadInst *> loads;
        for (llvm::User *u : gv.users()) {
            if (auto *li = llvm::dyn_cast<llvm::LoadInst>(u)) {
                loads.push_back(li);
            }
        }
        for (llvm::LoadInst *li : loads) {
            li->replaceAllUsesWith(val);
            li->eraseFromParent();
            stats.globals_replaced++;
        }
    }

    // Pass 2: Specialize `air.function_constant*` intrinsic calls + fold constant branches
    for (llvm::Function &fn : mod) {
        if (fn.isDeclaration()) continue;
        std::vector<llvm::CallInst *> calls;
        for (llvm::BasicBlock &bb : fn) {
            for (llvm::Instruction &inst : bb) {
                if (auto *ci = llvm::dyn_cast<llvm::CallInst>(&inst)) {
                    if (llvm::Function *callee = ci->getCalledFunction()) {
                        llvm::StringRef cname = callee->getName();
                        if (cname.contains("function_constant") && ci->arg_size() >= 1) {
                            calls.push_back(ci);
                        }
                    }
                }
            }
        }
        for (llvm::CallInst *ci : calls) {
            auto *idx_ci = llvm::dyn_cast<llvm::ConstantInt>(ci->getArgOperand(0));
            if (!idx_ci) continue;
            const a650_fn_const_t *fc =
                a650_fn_const_find_index(consts, static_cast<uint16_t>(idx_ci->getZExtValue()));
            if (!fc) continue;
            llvm::Constant *val = materialize_constant(ci->getType(), *fc);
            if (!val) continue;
            ci->replaceAllUsesWith(val);
            ci->eraseFromParent();
            stats.intrinsics_replaced++;
        }

        // Fold trivial conditional branches (`br i1 true/false`) created by specialization
        for (llvm::BasicBlock &bb : fn) {
            auto *br = llvm::dyn_cast<llvm::BranchInst>(bb.getTerminator());
            if (!br || !br->isConditional()) continue;
            if (auto *cond = llvm::dyn_cast<llvm::ConstantInt>(br->getCondition())) {
                llvm::BasicBlock *target = cond->isOne() ? br->getSuccessor(0) : br->getSuccessor(1);
                llvm::BasicBlock *dead = cond->isOne() ? br->getSuccessor(1) : br->getSuccessor(0);
                if (dead != target) dead->removePredecessor(&bb);
                llvm::BranchInst::Create(target, br);
                br->eraseFromParent();
                stats.branches_folded++;
            }
        }
    }

    if (stats_out) *stats_out = stats;
    return 0;
}

} // namespace pipa

#endif // PIPA_HAVE_MESA_IR3
