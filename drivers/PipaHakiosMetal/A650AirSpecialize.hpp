// SPDX-License-Identifier: MIT
// LLVM IR specialization pass for Apple AIR function constants prior to Mesa NIR -> Adreno 650 IR3.
#ifndef PIPA_A650_AIR_SPECIALIZE_HPP
#define PIPA_A650_AIR_SPECIALIZE_HPP

#include "A650FunctionConstants.h"

#ifdef PIPA_HAVE_MESA_IR3
#include <llvm/IR/Module.h>
#endif

namespace pipa {

struct AirSpecializeStats {
    uint32_t globals_replaced = 0;
    uint32_t intrinsics_replaced = 0;
    uint32_t branches_folded = 0;
};

#ifdef PIPA_HAVE_MESA_IR3
// Specialize `air.function_constant` / `metal.function_constant` globals and calls in `mod`
// using `consts`, then fold constant conditional branches before NIR lowering.
int specialize_air_module_constants(llvm::Module &mod,
                                    const a650_fn_const_set_t *consts,
                                    AirSpecializeStats *stats_out = nullptr);
#endif

} // namespace pipa

#endif // PIPA_A650_AIR_SPECIALIZE_HPP
