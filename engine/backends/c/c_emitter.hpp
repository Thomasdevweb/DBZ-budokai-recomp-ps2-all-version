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
    std::uint32_t code_variants = 0; // <prefix>_code_variants: Ps2Ctx.variant bits the code reads (DEC-130)
};

std::string emit_c(const std::vector<ir::Function>& functions, const CEmitOptions& opt = {});

// Same module split into `parts` C files that compile separately (in
// parallel) and link together: each repeats the header and every prototype,
// bodies go in address order balanced by size, part 0 holds the table.
// parts == 1 gives exactly emit_c().
std::vector<std::string> emit_c_parts(const std::vector<ir::Function>& functions, std::size_t parts,
                                      const CEmitOptions& opt = {});

std::string c_function_name(std::uint32_t entry);

} // namespace ps2::backend
