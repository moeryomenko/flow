#include "affine.hpp"

#include <algorithm>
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

bool probe_avx2(std::span<std::byte const> input,
                detail::kernel_work::probe_state &state, std::uint8_t rounds,
                bool prefetch) noexcept {
  // Keep the demand-only indices in registers between gathers.
  if (!prefetch) {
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
    }
    // An out-of-range value on the final hop must also become UINT32_MAX.
    index = _mm256_blendv_epi8(invalid, index, active);
    std::memcpy(state.next.data(), &index, sizeof(index));
    // Preserve logical yield points after all lanes die.
    state.remaining -= steps;

    return state.remaining != 0;
  }

  auto const count = input.size() / sizeof(std::uint32_t);

  constexpr auto terminal = std::numeric_limits<std::uint32_t>::max();

  auto const *table = reinterpret_cast<int const *>(input.data());
  for (std::uint8_t round = 0; round != rounds && state.remaining != 0;
       ++round, --state.remaining) {
    std::array<int, 8> indices{};

    std::array<int, 8> active{};

    for (std::size_t lane = 0; lane != state.chains; ++lane) {
      if (state.next[lane] < count) {
        indices[lane] = static_cast<int>(state.next[lane]);
        active[lane] = -1;
      }
    }

    __m256i offsets;

    __m256i mask;

    std::memcpy(&offsets, indices.data(), sizeof(offsets));

    std::memcpy(&mask, active.data(), sizeof(mask));
    auto const gathered = _mm256_mask_i32gather_epi32(
        _mm256_set1_epi32(-1), table, offsets, mask, sizeof(std::uint32_t));
    std::memcpy(state.next.data(), &gathered, sizeof(gathered));
    for (std::size_t lane = 0; lane != state.chains; ++lane) {
      auto &next = state.next[lane];
      if (next >= count) {
        next = terminal;
      } else if (prefetch && state.remaining > 1) {
        _mm_prefetch(reinterpret_cast<char const *>(
                         input.data() + next * sizeof(std::uint32_t)),
                     _MM_HINT_T0);
      }
    }
  }
  return state.remaining != 0;
}

} // namespace sched_flow::cpu::kernels
