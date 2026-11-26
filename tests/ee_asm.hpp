// Tiny instruction encoders for tests (field packing only, no assembler).
#pragma once

#include <cstdint>
#include <vector>

namespace asmt {

constexpr std::uint32_t R(std::uint32_t rs, std::uint32_t rt, std::uint32_t rd, std::uint32_t sa, std::uint32_t funct,
                          std::uint32_t op = 0) {
    return (op << 26) | (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct;
}
constexpr std::uint32_t I(std::uint32_t op, std::uint32_t rs, std::uint32_t rt, std::int32_t imm) {
    return (op << 26) | (rs << 21) | (rt << 16) | (static_cast<std::uint32_t>(imm) & 0xffff);
}
constexpr std::uint32_t Jt(std::uint32_t op, std::uint32_t target) { return (op << 26) | ((target >> 2) & 0x03ffffff); }
// Branch from `at` to `target` (offset relative to at + 4).
constexpr std::uint32_t B(std::uint32_t op, std::uint32_t rs, std::uint32_t rt, std::uint32_t at, std::uint32_t target) {
    return I(op, rs, rt, static_cast<std::int32_t>(target - (at + 4)) / 4);
}

enum : std::uint32_t { zero = 0, at = 1, v0 = 2, v1 = 3, a0 = 4, a1 = 5, t0 = 8, sp = 29, ra = 31 };

constexpr std::uint32_t NOP = 0;
constexpr std::uint32_t JR_RA = R(ra, 0, 0, 0, 0x08);
constexpr std::uint32_t RESERVED = 0x4c000000; // primary opcode 0x13: reserved on the EE

inline std::vector<std::uint8_t> to_bytes(const std::vector<std::uint32_t>& words) {
    std::vector<std::uint8_t> b;
    for (auto w : words)
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(w >> (8 * i)));
    return b;
}

} // namespace asmt
