#include "affine.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>

namespace sched_flow::cpu::kernels {

void affine_avx2(std::span<std::byte const> input, std::span<std::byte> output,
                 dispatch_options params, store_mode stores) noexcept {
  affine(
      input, output, params, stores,
      [](float x) noexcept { return _mm256_set1_ps(x); },
      [](__m256 elements, __m256 scale, __m256 bias) noexcept {
        return _mm256_add_ps(_mm256_mul_ps(elements, scale), bias);
      },
      [](float *dst, __m256 x) noexcept { _mm256_stream_ps(dst, x); });
}

namespace {
template <bool Prefetch>
bool probe_step(std::span<std::byte const> input,
                detail::kernel_work::probe_state &state,
                std::uint8_t rounds) noexcept {
  auto const steps = std::min(rounds, state.remaining);
  if (steps == 0)
    return state.remaining != 0;
  // Dispatch validation guarantees at most INT32_MAX entries.
  auto const count = static_cast<int>(input.size() / sizeof(std::uint32_t));
  auto const *table = reinterpret_cast<int const *>(input.data());

  constexpr auto sign_bit = std::numeric_limits<int>::min();

  auto const invalid = _mm256_set1_epi32(-1);

  auto const sign = _mm256_set1_epi32(sign_bit);
  auto const limit = _mm256_xor_si256(_mm256_set1_epi32(count), sign);
  auto const valid = [=](__m256i index) noexcept {
    // Flipping the sign bit maps unsigned order to signed order.
    return _mm256_cmpgt_epi32(limit, _mm256_xor_si256(index, sign));
  };

  __m256i index;

  std::memcpy(&index, state.next.data(), sizeof(index));
  auto const lanes =
      _mm256_cmpgt_epi32(_mm256_set1_epi32(static_cast<int>(state.chains)),
                         _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
  auto active = _mm256_and_si256(lanes, valid(index));
  for (std::uint8_t round = 0; round != steps; ++round) {
    if (_mm256_testz_si256(active, active))
      break;
    // Invalid and stale tail lanes receive UINT32_MAX and stay inactive.
    index = _mm256_mask_i32gather_epi32(invalid, table, index, active,
                                        sizeof(std::uint32_t));
    active = valid(index);
    if constexpr (Prefetch) {
      // The next hop can belong to a later segment.
      if (state.remaining - round > 1) {
        std::array<std::uint32_t, 8> indices;
        std::memcpy(indices.data(), &index, sizeof(index));
        auto const lane_mask = _mm256_movemask_ps(_mm256_castsi256_ps(active));
        auto bits = static_cast<unsigned>(lane_mask);
        while (bits != 0) {
          auto const lane = std::countr_zero(bits);
          auto const offset = indices[lane] * sizeof(std::uint32_t);
          auto const *next =
              reinterpret_cast<char const *>(input.data() + offset);
          _mm_prefetch(next, _MM_HINT_T0);
          bits &= bits - 1;
        }
      }
    }
  }
  // An out-of-range value on the final hop must also become UINT32_MAX.
  index = _mm256_blendv_epi8(invalid, index, active);
  std::memcpy(state.next.data(), &index, sizeof(index));
  // Preserve logical yield points after all lanes die.
  state.remaining -= steps;

  return state.remaining != 0;
}
} // namespace

bool probe_avx2(std::span<std::byte const> input,
                detail::kernel_work::probe_state &state, std::uint8_t rounds,
                bool prefetch) noexcept {
  return prefetch ? probe_step<true>(input, state, rounds)
                  : probe_step<false>(input, state, rounds);
}

} // namespace sched_flow::cpu::kernels
