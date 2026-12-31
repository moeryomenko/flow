#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace flow::cpu::kernels {
// One admitted segment. The caller validates a whole number of int32_t words.
inline constexpr std::size_t reduction_elements = 1024;
std::uint64_t positive_square_sum_avx2(std::span<std::byte const>) noexcept;
} // namespace flow::cpu::kernels
