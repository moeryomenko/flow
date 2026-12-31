#include <flow/cpu/primitives.hpp>

#include <immintrin.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace {
namespace simd = flow::cpu::simd;
using cursor = simd::batch<8, simd::mode::refill>;

struct packet {
  std::size_t base;
  cursor work;
  std::array<int, 8> indices{};
  std::array<unsigned, 8> remaining{};

  bool round(std::span<int const> table, std::span<int const> starts,
             std::span<unsigned const> hops, std::span<int> out) noexcept {
    return work.advance(1, [&](cursor::group const &g) noexcept {
      for (std::size_t i = 0; i < indices.size(); ++i) {
        if (g.fresh.test(i)) {
          auto const id = base + g.ids[i];
          indices[i] = starts[id];
          remaining[i] = hops[id];
        }
      }

      auto const invalid = _mm256_set1_epi32(-1);

      auto const limit = _mm256_set1_epi32(static_cast<int>(table.size()));
      auto const valid = [=](__m256i p) noexcept {
        return _mm256_and_si256(_mm256_cmpgt_epi32(p, invalid),
                                _mm256_cmpgt_epi32(limit, p));
      };

      auto const flags = _mm256_set1_epi32(static_cast<int>(g.active.bits()));

      auto const bits = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
      auto const live = _mm256_cmpeq_epi32(_mm256_and_si256(flags, bits), bits);

      __m256i current;

      std::memcpy(&current, indices.data(), sizeof(current));
      auto const enabled = _mm256_and_si256(live, valid(current));

      auto const *base_ptr = table.data();
      auto const next =
          _mm256_mask_i32gather_epi32(invalid, base_ptr, current, enabled, 4);
      auto const checked = _mm256_blendv_epi8(invalid, next, valid(next));
      std::memcpy(indices.data(), &checked, sizeof(checked));

      std::array<bool, 8> finished{};
      for (std::size_t i = 0; i < indices.size(); ++i) {
        if (!g.active.test(i))
          continue;

        int const p = indices[i];
        if (--remaining[i] == 0 || p < 0) {
          out[base + g.ids[i]] = p;
          finished[i] = true;
        } else {
          // A later round follows this checked index after the other packet.
          _mm_prefetch(reinterpret_cast<char const *>(table.data() + p),
                       _MM_HINT_T0);
        }
      }

      return simd::ballot(g.active, finished);
    });
  }
};
} // namespace

// Test-only synchronous driver. The caller owns disjoint inputs and output.
bool amac_avx2(std::span<int const> table, std::span<int const> starts,
               std::span<unsigned const> hops, std::span<int> out) noexcept {
  if (table.empty() || table.size() > std::numeric_limits<int>::max() ||
      starts.size() != hops.size() || starts.size() != out.size())
    return false;
  for (auto count : hops)
    if (count == 0 || count > 64)
      return false;

  auto const split = starts.size() / 2;
  packet a{0, cursor{split}};

  packet b{split, cursor{starts.size() - split}};
  for (;;) {
    auto const first = a.round(table, starts, hops, out);

    auto const second = b.round(table, starts, hops, out);
    if (!first && !second)
      return true;
  }
}
