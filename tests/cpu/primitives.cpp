#include <flow/cpu/primitives.hpp>

#include <boost/ut.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>

namespace {
namespace simd = flow::cpu::simd;
using boost::ut::expect;
using simd::mask;

static_assert(!std::is_convertible_v<unsigned, mask<8>>);
static_assert(!std::is_convertible_v<mask<4>, mask<8>>);
static_assert(sizeof(mask<8>) == 1 && sizeof(mask<16>) == 2);
static_assert(sizeof(mask<32>) == 4 && sizeof(mask<64>) == 8);
static_assert(mask<1>{3}.all() && !mask<1>{2}.any());
static_assert(mask<7>::prefix(12).bits() == 127);
static_assert(mask<64>::prefix(64).all());
static_assert(mask<64>::prefix(64).rank(64) == 64);
static_assert(mask<64>::prefix(64).rank(0) == 0);
static_assert(!mask<64>::prefix(64).test(64));
static_assert((~mask<64>::prefix(63)).bits() == (std::uint64_t{1} << 63));

constexpr std::array<int const, 2> immutable{1, 2};
static_assert(simd::select(mask<2>{1}, immutable, immutable)[1] == 2);
static_assert(simd::compress(mask<2>{2}, immutable)[0] == 2);
static_assert(simd::expand(mask<2>{2}, immutable)[1] == 1);

template <class Step>
concept permitted =
    requires(simd::batch<8> &work, Step step) { work.advance(1, step); };

static_assert(!permitted<decltype([](auto const &) { return mask<8>{}; })>);
static_assert(!permitted<decltype([](auto const &) noexcept { return 1U; })>);

bool votes() {
  for (unsigned selected = 0; selected < 256; ++selected) {
    auto const members = mask<8>{selected};
    for (unsigned flags = 0; flags < 256; ++flags) {
      std::array<bool, 8> yes{};
      std::size_t n{};
      for (std::size_t i = 0; i < 8; ++i) {
        if (members.rank(i) != n)
          return false;

        yes[i] = (flags & (1U << i)) != 0;
        n += (selected >> i) & 1U;
      }

      auto const result = simd::ballot(members, yes);
      if (members.count() != n || result.bits() != (flags & selected) ||
          result.all(members) != ((flags & selected) == selected) ||
          result.any(members) != ((flags & selected) != 0))
        return false;
    }
  }

  return true;
}

bool packing() {
  constexpr std::array values{10, 11, 12, 13, 14, 15, 16, 17};
  std::array<int, 8> off{};
  off.fill(-1);

  for (unsigned flags = 0; flags < 256; ++flags) {
    auto const active = mask<8>{flags};
    auto const packed = simd::compress(active, values, -1);
    auto const restored = simd::expand(active, packed, -1);
    if (restored != simd::select(active, values, off))
      return false;

    std::size_t next{};
    for (std::size_t i = 0; i < values.size(); ++i) {
      if ((flags & (1U << i)) != 0) {
        if (packed[next++] != values[i] || restored[i] != values[i])
          return false;
      } else if (restored[i] != -1) {
        return false;
      }
    }

    for (; next < packed.size(); ++next)
      if (packed[next] != -1)
        return false;
  }

  return true;
}

void exact_reads() {
  constexpr std::array input{30, 40, 50};
  auto const tail = simd::masked_load(mask<4>{13}, std::span(input), -1);
  expect(tail.valid == mask<4>{5});
  expect(tail.values == std::array{30, -1, 50, -1});

  auto const none = simd::masked_load(mask<4>{15}, std::span<int>{});
  expect(!none.valid.any());
  expect(none.values == std::array<int, 4>{});

  constexpr std::array indices{2, -1, 0, 3, 0, 0, 2, 1};
  auto const read =
      simd::gather_checked(mask<8>{0x7f}, std::span(input), indices, -1);
  expect(read.valid == mask<8>{0x75});
  expect(read.values == std::array{50, -1, 30, -1, 30, 30, 50, -1});

  std::array<int, 2> data{7, 8};
  constexpr std::array<std::uint64_t, 2> offsets{
      std::numeric_limits<std::uint64_t>::max(), 1};
  auto const wide =
      simd::gather_checked(mask<2>{3}, std::span<int>(data), offsets);
  expect(wide.valid == mask<2>{2});
  expect(wide.values == std::array{0, 8});

  expect(!simd::gather_checked(mask<8>{255}, std::span<int const>{}, indices)
              .valid.any());
}

void bounded_steps() {
  simd::batch<2> work{3};
  unsigned rounds{};
  auto step = [&](auto const &g) noexcept {
    ++rounds;
    switch (rounds) {
    case 1:
      expect(g.active.all() && g.fresh.all());
      expect(g.ids[0] == 0 && g.ids[1] == 1);
      return mask<2>{1};
    case 2:
      expect(g.active == mask<2>{2} && !g.fresh.any() && g.ids[1] == 1);
      return mask<2>{1}; // Inactive completion cannot retire a future ID.
    case 3:
      expect(g.active == mask<2>{2} && !g.fresh.any() && g.ids[1] == 1);
      return mask<2>{2};
    default:
      expect(g.active == mask<2>{1} && g.fresh == g.active && g.ids[0] == 2);
      return mask<2>{3};
    }
  };

  expect(work.advance(0, step));
  expect(rounds == 0);
  expect(work.advance(2, step));
  expect(rounds == 2);
  expect(work.advance(1, step));
  expect(!work.advance(8, step));
  expect(!work.advance(1, step));
  expect(!simd::batch<2>{0}.advance(1, step));
  expect(rounds == 4);
}

template <simd::mode Policy> void independent() {
  constexpr std::array costs{5U, 1U, 1U, 3U, 4U, 2U, 1U, 3U, 2U};
  simd::batch<4, Policy> work{costs.size()};
  std::array<unsigned, 4> remaining{};
  std::array<std::size_t, 4> owners{};
  std::array<unsigned, costs.size()> visits{};
  std::size_t next{};
  unsigned rounds{};
  auto step = [&](auto const &g) noexcept {
    ++rounds;
    if (rounds == 2) {
      if constexpr (Policy == simd::mode::fixed)
        expect(!g.fresh.any() && g.active.bits() == 9);
      else
        expect(g.fresh.bits() == 6 && g.ids[1] == 4 && g.ids[2] == 5);
    }

    std::array<bool, 4> completed{};
    for (std::size_t i = 0; i < remaining.size(); ++i) {
      if (!g.active.test(i))
        continue;

      auto const id = g.ids[i];
      if (g.fresh.test(i)) {
        expect(remaining[i] == 0 && id == next);
        owners[i] = id;
        remaining[i] = costs.at(id);
        ++next;
      }

      expect(owners[i] == id && remaining[i] != 0);
      ++visits.at(id);
      completed[i] = --remaining[i] == 0;
    }

    return simd::ballot(g.active, completed);
  };

  for (unsigned turn = 0; turn < 24 && work.advance(1, step); ++turn) {
    expect(rounds == turn + 1);
  }

  expect(!work.advance(0, step));
  expect(next == costs.size() && visits == costs);
  expect(rounds == (Policy == simd::mode::fixed ? 11U : 6U));
}
} // namespace

int main() {
  using namespace boost::ut;
  [[maybe_unused]] suite primitives = [] {
    "primitives/all participant and vote combinations"_test = [] {
      expect(votes());
    };

    "primitives/stable compression and expansion"_test = [] {
      expect(packing());
    };

    "primitives/ordered local transform and reduction"_test = [] {
      constexpr std::array<unsigned, 5> a{1, 4, 3, 5, 6};
      unsigned calls{};
      auto const map = [&](unsigned x) noexcept {
        ++calls;
        return x + 1U;
      };
      auto const combine = [](unsigned n, unsigned v) noexcept {
        return n * 10U + v;
      };
      auto const result =
          simd::transform_reduce(mask<5>{21}, a, 9U, map, combine);
      expect(result == 9247U && calls == 3U);
      expect(simd::transform_reduce(mask<5>{}, a, result, map, combine) ==
             result);
      expect(calls == 3U);
    };

    "primitives/exact slices and invalid indices"_test = exact_reads;
    "primitives/finite work and fixed membership"_test = bounded_steps;
    "primitives/fixed independent states"_test = independent<simd::mode::fixed>;
    "primitives/refilled independent states"_test =
        independent<simd::mode::refill>;
  };

  return cfg<override>.run();
}
