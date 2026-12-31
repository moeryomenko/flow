#include "refill.hpp"

#include <boost/ut.hpp>

#include <sched.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>

namespace {
using word = std::uint32_t;
constexpr word bad = std::numeric_limits<word>::max();
constexpr word unwritten = 0xa5a5a5a5U;
constexpr std::array<word, 12> links{1,  2, 0, 4, bad,         6,
                                     12, 0, 8, 7, 0x80000000U, 10};
constexpr std::array<word, 16> seeds{
    0, bad, 3, 4, 8, 5, 12, 2, 13, 11, 10, 6, 7, 1, bad - 1, 0x80000000U};
constexpr std::size_t capacity = 35;

bool available() {
  int const cpu = sched_getcpu();
  if (cpu < 0 || cpu >= CPU_SETSIZE)
    return false;

  cpu_set_t set{};
  CPU_SET(static_cast<std::size_t>(cpu), &set);

  return sched_setaffinity(0, sizeof set, &set) == 0 &&
         __builtin_cpu_supports("avx2");
}

bool compare(std::span<std::byte const> table,
             std::span<std::byte const> starts, std::span<std::byte> output,
             std::uint8_t hops, std::uint8_t rounds) {
  auto const n = starts.size() / sizeof(word);
  std::array<word, capacity> expected{};
  std::array<unsigned, capacity> finish{};
  std::array<unsigned, 8> free_at{};

  // Independent scalar oracle. A chain starts on the earliest free lane.
  // An invalid start consumes one logical round, with no table access.
  for (std::size_t id = 0; id < n; ++id) {
    auto slot = std::min_element(free_at.begin(), free_at.end());
    auto p = seeds[id % seeds.size()];
    for (unsigned j = 0; j < hops; ++j) {
      ++*slot;
      p = p < links.size() ? links[p] : bad;
      if (p >= links.size()) {
        p = bad;
        break;
      }
    }

    finish[id] = *slot;
    expected[id] = p;
  }

  auto const last = *std::max_element(free_at.begin(), free_at.end());
  namespace simd = flow::cpu::simd;
  simd::batch<8, simd::mode::refill> batch{n};
  std::array<word, 8> next{};
  std::array<std::uint8_t, 8> left{};
  std::memset(output.data(), 0xa5, output.size());

  for (unsigned elapsed = 0; elapsed < last;) {
    bool const pending = flow::cpu::kernels::refill_avx2(
        table, starts, output, batch, next, left, hops, rounds);
    elapsed += rounds;
    if (pending != (elapsed < last))
      return false;

    for (std::size_t id = 0; id < n; ++id) {
      word actual{};
      std::memcpy(&actual, output.data() + id * sizeof(word), sizeof(word));
      if (actual != (finish[id] <= elapsed ? expected[id] : unwritten))
        return false;
    }
  }

  return !flow::cpu::kernels::refill_avx2(table, starts, output, batch, next,
                                          left, hops, rounds);
}

bool guarded() {
  long const pages = sysconf(_SC_PAGESIZE);
  if (pages <= 0 || static_cast<std::size_t>(pages) < capacity * sizeof(word))
    return false;

  auto const size = static_cast<std::size_t>(pages);
  auto *raw =
      mmap(nullptr, 7 * size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (raw == MAP_FAILED)
    return false;

  auto *table = static_cast<std::byte *>(raw) + size;
  auto *starts = table + 2 * size;
  auto *out = starts + 2 * size;
  bool ok = mprotect(out, size, PROT_READ | PROT_WRITE) == 0;
  for (std::size_t n = 1; ok && n <= capacity; ++n) {
    for (bool end : {false, true}) {
      auto const bytes = n * sizeof(word);
      auto const offset = end ? size - bytes : 0;
      auto *data = table + (end ? size - links.size() * sizeof(word) : 0);
      if (mprotect(table, size, PROT_READ | PROT_WRITE) != 0 ||
          mprotect(starts, size, PROT_READ | PROT_WRITE) != 0) {
        ok = false;
        break;
      }

      std::memcpy(data, links.data(), links.size() * sizeof(word));
      for (std::size_t i = 0; i < n; ++i)
        std::memcpy(starts + offset + i * sizeof(word),
                    &seeds[i % seeds.size()], sizeof(word));

      if (mprotect(table, size, PROT_READ) != 0 ||
          mprotect(starts, size, PROT_READ) != 0) {
        ok = false;
        break;
      }

      for (auto hops : std::array<std::uint8_t, 6>{1, 2, 7, 8, 9, 64}) {
        for (std::uint8_t rounds = 1; rounds <= 8 && rounds <= hops; ++rounds) {
          if (!compare({data, links.size() * sizeof(word)},
                       {starts + offset, bytes}, {out + offset, bytes}, hops,
                       rounds)) {
            std::fprintf(stderr, "refill mismatch n=%zu hops=%u rounds=%u\n", n,
                         static_cast<unsigned>(hops),
                         static_cast<unsigned>(rounds));
            ok = false;
            break;
          }
        }
        if (!ok)
          break;
      }
      if (!ok)
        break;
    }
  }

  return munmap(raw, 7 * size) == 0 && ok;
}
} // namespace

int main() {
  using namespace boost::ut;
  if (!available()) {
    std::puts("no pinned AVX2 CPU");
    return 77;
  }

  "refill/guarded tails, completion rounds and stable IDs"_test = [] {
    expect(guarded());
  };

  return cfg<override>.run();
}
