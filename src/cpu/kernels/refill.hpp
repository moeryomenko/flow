#pragma once

#include <flow/cpu/primitives.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace flow::cpu::kernels {
// One admitted segment. The caller validates the slices, hop/round bounds
// and table size, and initializes one batch for the entire output range.
bool refill_avx2(std::span<std::byte const> table,
                 std::span<std::byte const> starts, std::span<std::byte> output,
                 simd::batch<8, simd::mode::refill> &batch,
                 std::array<std::uint32_t, 8> &next,
                 std::array<std::uint8_t, 8> &left, std::uint8_t hops,
                 std::uint8_t rounds) noexcept;
} // namespace flow::cpu::kernels
