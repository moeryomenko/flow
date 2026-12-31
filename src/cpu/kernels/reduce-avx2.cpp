#include "reduce.hpp"

#include <immintrin.h>

#include <array>
#include <cstring>

namespace flow::cpu::kernels {
std::uint64_t
positive_square_sum_avx2(std::span<std::byte const> input) noexcept {
  auto const zero = _mm256_setzero_si256();
  auto even = zero;
  auto odd = zero;

  while (input.size() >= sizeof(__m256i)) {
    __m256i values;

    std::memcpy(&values, input.data(), sizeof values);
    auto const positive = _mm256_max_epi32(values, zero);
    auto const high = _mm256_srli_epi64(positive, 32);
    even = _mm256_add_epi64(even, _mm256_mul_epu32(positive, positive));
    odd = _mm256_add_epi64(odd, _mm256_mul_epu32(high, high));
    input = input.subspan(sizeof values);
  }

  auto const sums = _mm256_add_epi64(even, odd);

  std::array<std::uint64_t, 4> lanes;
  std::memcpy(lanes.data(), &sums, sizeof sums);
  auto result = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);

  while (input.size() >= sizeof(std::int32_t)) {
    std::int32_t x;

    std::memcpy(&x, input.data(), sizeof x);
    if (x > 0) {
      auto const y = static_cast<std::uint64_t>(x);
      result += y * y;
    }

    input = input.subspan(sizeof x);
  }

  return result;
}
} // namespace flow::cpu::kernels
