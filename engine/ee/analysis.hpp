// Static analysis of EE code: function discovery, control-flow graphs,
// jump-table resolution and word classification.
//
// Discovery is conservative and explicit about provenance: every function
// records why it was considered code (entry point, direct call, code or data
// pointer). Nothing here executes the analysed program.
#pragma once

#include "ee/ee_isa.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ps2::ee {

// A contiguous range of guest memory with file-backed bytes (e.g. one ELF
// PT_LOAD segment's file part).
class CodeImage {
public:
    CodeImage(std::uint32_t base, std::span<const std::uint8_t> bytes) : base_(base), bytes_(bytes) {}
    std::uint32_t base() const { return base_; }
    std::uint32_t end() const { return base_ + static_cast<std::uint32_t>(bytes_.size()); }
    std::size_t word_count() const { return bytes_.size() / 4; }
    bool contains_word(std::uint32_t addr) const {
        return (addr & 3) == 0 && addr >= base_ && addr - base_ + 4 <= bytes_.size();
    }
    std::optional<std::uint32_t> word(std::uint32_t addr) const;
    std::span<const std::uint8_t> bytes() const { return bytes_; }

private:
    std::uint32_t base_;
    std::span<const std::uint8_t> bytes_;
};

enum class Origin : std::uint8_t { Entry, Call, TailCall, CodePointer, DataPointer };
const char* origin_name(Origin o);

enum class BlockEnd : std::uint8_t {
    Fallthrough,   // next instruction is a block leader
    Branch,        // conditional branch (taken + not-taken successors)
    Jump,          // intra-function unconditional jump
    TailCall,      // jump to another function's entry
    Return,        // jr $ra
    JumpTable,     // jr through a resolved jump table
    IndirectJump,  // jr through an unresolved register value
    Stop,          // eret / break
};
const char* block_end_name(BlockEnd e);

struct BasicBlock {
    std::uint32_t start = 0;
    std::uint32_t end = 0; // exclusive, includes the delay slot
    BlockEnd kind = BlockEnd::Fallthrough;
    std::vector<std::uint32_t> successors;
};

struct JumpTable {
    std::uint32_t jr_addr = 0;
    std::uint32_t table_addr = 0;
    std::uint32_t entries = 0;
    bool bounded = false; // bound found via sltiu; otherwise table read until an invalid target
};

struct Function {
    std::uint32_t entry = 0;
    Origin origin = Origin::Call;
    std::vector<BasicBlock> blocks; // sorted by start
    std::vector<std::uint32_t> calls;      // direct call targets (jal, bal)
    std::vector<std::uint32_t> tail_calls; // j to other function entries
    std::vector<JumpTable> jump_tables;
    std::vector<std::uint32_t> unresolved_indirect; // jr (not $ra) left unresolved
    std::uint32_t indirect_calls = 0;              // jalr count
    std::vector<std::uint32_t> constants;          // lui-built addresses inside the image
    std::size_t instruction_count() const;
};

struct Rejected {
    std::uint32_t entry;
    Origin origin;
    std::string reason;
};

enum class WordClass : std::uint8_t { UnreachedValid, UnreachedInvalid, Code, JumpTableData };

struct AnalysisOptions {
    bool scan_code_pointers = true;
    bool scan_data_pointers = true;
    std::size_t max_function_instructions = 200'000;
    int max_pointer_rounds = 256;
};

struct AnalysisResult {
    std::map<std::uint32_t, Function> functions;
    std::vector<Rejected> rejected;
    std::vector<WordClass> word_class; // one per image word
    std::map<std::string, std::size_t> op_histogram_code; // mnemonic -> count, reached code only
    int pointer_rounds = 0;   // discovery rounds performed
    bool converged = false;   // false if max_pointer_rounds was hit while still growing
    std::size_t count(WordClass c) const;
};

AnalysisResult analyze_code(const CodeImage& image, std::uint32_t entry, const AnalysisOptions& opt = {});

} // namespace ps2::ee
