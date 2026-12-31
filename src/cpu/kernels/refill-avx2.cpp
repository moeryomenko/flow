#include "refill.hpp"

#include <immintrin.h>

#include <cstring>
#include <limits>

namespace flow::cpu::kernels {
bool refill_avx2(std::span<std::byte const> table,
                 std::span<std::byte const> starts, std::span<std::byte> output,
                 simd::batch<8, simd::mode::refill> &batch,
                 std::array<std::uint32_t, 8> &next,
                 std::array<std::uint8_t, 8> &left, std::uint8_t hops,
                 std::uint8_t rounds) noexcept {
  constexpr auto word = sizeof(std::uint32_t);

  constexpr auto invalid = std::numeric_limits<std::uint32_t>::max();

  auto const *base = reinterpret_cast<int const *>(table.data());
  auto const limit = _mm256_set1_epi32(static_cast<int>(table.size() / word));

  auto const none = _mm256_set1_epi32(-1);
  auto const valid = [=](__m256i index) noexcept {
    // The certified table has at most INT32_MAX entries.
    return _mm256_and_si256(_mm256_cmpgt_epi32(index, none),
                            _mm256_cmpgt_epi32(limit, index));
  };

  return batch.advance(rounds, [&](auto const &g) noexcept {
    for (std::size_t i = 0; i < next.size(); ++i) {
      if (g.fresh.test(i)) {
        std::memcpy(&next[i], starts.data() + g.ids[i] * word, word);
        left[i] = hops;
      }
    }

    auto const flags = _mm256_set1_epi32(static_cast<int>(g.active.bits()));
    auto const bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
    auto const active = _mm256_cmpeq_epi32(_mm256_and_si256(flags, bits), bits);

    __m256i index;

    std::memcpy(&index, next.data(), sizeof(index));
    auto const enabled = _mm256_and_si256(active, valid(index));
    auto const loaded =
        _mm256_mask_i32gather_epi32(none, base, index, enabled, word);
    // Check even the last hop. Inactive slots cannot issue a demand load.
    auto const checked = _mm256_blendv_epi8(none, loaded, valid(loaded));
    std::memcpy(next.data(), &checked, sizeof(checked));

    std::array<bool, 8> done{};

    for (std::size_t i = 0; i < next.size(); ++i) {
      if (g.active.test(i) && (--left[i] == 0 || next[i] == invalid)) {
        std::memcpy(output.data() + g.ids[i] * word, &next[i], word);
        left[i] = 0;
        done[i] = true;
      }
    }

    return simd::ballot(g.active, done);
  });
}
} // namespace flow::cpu::kernels
