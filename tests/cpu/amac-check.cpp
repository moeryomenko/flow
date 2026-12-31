#include <boost/ut.hpp>

#include <sched.h>

#include <array>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <span>

bool amac_avx2(std::span<int const> table, std::span<int const> starts,
               std::span<unsigned const> hops, std::span<int> out) noexcept;

namespace {
bool available() {
  int const cpu = sched_getcpu();
  if (cpu < 0 || cpu >= CPU_SETSIZE)
    return false;

  cpu_set_t selected{};
  CPU_SET(static_cast<std::size_t>(cpu), &selected);

  return sched_setaffinity(0, sizeof(selected), &selected) == 0 &&
         __builtin_cpu_supports("avx2");
}

int follow(std::span<int const> table, int p, unsigned hops) {
  for (unsigned i = 0; i < hops; ++i) {
    if (p < 0 || static_cast<std::size_t>(p) >= table.size())
      return -1;

    p = table[static_cast<std::size_t>(p)];
  }

  return p < 0 || static_cast<std::size_t>(p) >= table.size() ? -1 : p;
}

bool compare() {
  constexpr std::array table{
      1, 2, 0, 4, -1, 6, 11, 0, 8, 7, std::numeric_limits<int>::min()};
  std::array<int, 67> starts{};
  std::array<unsigned, 67> hops{};
  std::array<int, 67> out{};
  for (std::size_t i = 0; i < starts.size(); ++i) {
    starts[i] = static_cast<int>((i * 11) % 17) - 2;
    hops[i] = 1U + static_cast<unsigned>((i * 31) % 64);
  }

  starts[0] = std::numeric_limits<int>::max();
  starts[1] = 6;
  hops[1] = 1;
  starts[2] = 0;
  hops[2] = 64;
  for (std::size_t n = 0; n <= starts.size(); ++n) {
    out.fill(-2);
    if (!amac_avx2(table, std::span(starts).first(n), std::span(hops).first(n),
                   std::span(out).first(n)))
      return false;

    for (std::size_t i = 0; i < out.size(); ++i)
      if (out[i] != (i < n ? follow(table, starts[i], hops[i]) : -2))
        return false;
  }

  return true;
}

void rejection() {
  using boost::ut::expect;
  constexpr std::array table{0};
  std::array out{5};
  expect(!amac_avx2({}, table, std::array{1U}, out));
  expect(!amac_avx2(table, table, {}, out));
  expect(!amac_avx2(table, table, std::array{1U}, {}));
  expect(!amac_avx2(table, table, std::array{0U}, out));
  expect(!amac_avx2(table, table, std::array{65U}, out));
  expect(out[0] == 5);
}
} // namespace

int main() {
  if (!available()) {
    std::puts("Pinned AVX2 unavailable");
    return 77;
  }

  using namespace boost::ut;
  [[maybe_unused]] suite amac = [] {
    "amac/two interleaved AVX2 packets and irregular tails"_test = [] {
      expect(compare());
    };

    "amac/reject invalid geometry before writing"_test = rejection;
  };

  return cfg<override>.run();
}
