#include "reduce.hpp"

#include <boost/ut.hpp>

#include <sched.h>
#include <sys/mman.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>

namespace {
bool available() {
  int const cpu = sched_getcpu();
  if (cpu < 0 || cpu >= CPU_SETSIZE)
    return false;
  cpu_set_t set{};
  CPU_SET(static_cast<std::size_t>(cpu), &set);
  return sched_setaffinity(0, sizeof set, &set) == 0 &&
         __builtin_cpu_supports("avx2");
}

bool compare() {
  using namespace flow::cpu::kernels;
  using word = std::int32_t;
  constexpr auto hi = std::numeric_limits<word>::max();
  constexpr auto lo = std::numeric_limits<word>::min();
  constexpr std::array<word, 13> pattern{hi, lo, -1,     0, hi,  hi,        hi,
                                         hi, 42, 0x7fff, 2, -11, 0x12345678};
  long const pages = sysconf(_SC_PAGESIZE);
  if (pages <= 0 ||
      static_cast<std::size_t>(pages) < reduction_elements * sizeof(word))
    return false;
  auto const size = static_cast<std::size_t>(pages);
  auto *raw =
      mmap(nullptr, 3 * size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (raw == MAP_FAILED)
    return false;
  auto *page = static_cast<std::byte *>(raw) + size;
  bool ok = mprotect(page, size, PROT_READ | PROT_WRITE) == 0;
  std::array<word, reduction_elements> values{};
  std::uint64_t expected{};
  for (std::size_t n = 1; ok && n <= values.size(); ++n) {
    auto const x = values[n - 1] = pattern[(n - 1) % pattern.size()];
    auto const y = x > 0 ? static_cast<std::uint64_t>(x) : 0U;
    expected += y * y;
    auto const bytes = n * sizeof(word);
    for (auto *address : {page, page + size - bytes}) {
      std::memcpy(address, values.data(), bytes);
      if (positive_square_sum_avx2({address, bytes}) != expected) {
        std::fprintf(stderr, "mismatch at %zu words\n", n);
        ok = false;
        break;
      }
    }
  }
  return munmap(raw, 3 * size) == 0 && ok;
}
} // namespace

int main() {
  using namespace boost::ut;
  if (!available()) {
    std::puts("no pinned AVX2 CPU");
    return 77;
  }

  "reduce/all tails, extremes, wrap and protected boundaries"_test = [] {
    expect(compare());
  };
  return cfg<override>.run();
}
