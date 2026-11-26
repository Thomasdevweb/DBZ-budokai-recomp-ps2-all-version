// C backend: emits portable C11 from IR functions.
//
// Each guest function becomes `void f_XXXXXXXX(Ps2Ctx* c)`. Direct calls to
// functions of the same module are plain C calls; anything else goes through
// ps2_call() (table lookup, fault if unknown). The generated file also
// defines a sorted table `<prefix>_functions[]` for that dispatcher.
// Every emitted statement is preceded, per guest instruction, by a comment
// holding the original address and disassembly (address correspondence).
#pragma once

#include "ir/ir.hpp"

#include <string>
#include <vector>

namespace ps2::backend {

struct CEmitOptions {
    std::string table_prefix = "ps2_module"; // <prefix>_functions, <prefix>_function_count
    bool guest_comments = true;
};

std::string emit_c(const std::vector<ir::Function>& functions, const CEmitOptions& opt = {});

std::string c_function_name(std::uint32_t entry);

} // namespace ps2::backend
