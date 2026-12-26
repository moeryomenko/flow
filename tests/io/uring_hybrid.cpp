#include "adaptive_cases.hpp"
#include "hybrid_model.hpp"
#include <algorithm>
#include <array>
#include <boost/ut.hpp>
#include <cstdio>
#include <optional>
#include <random>
#include <span>
#include <type_traits>
#include <vector>

using flow::io::uring::hybrid_slots;
namespace {
// Check both dispatch paths against a plain occupied array after every step.
bool trace(unsigned n) {
  hybrid_slots slots(n);
  std::vector<std::optional<unsigned>> store;
  store.reserve(n);
  std::vector<bool> reference(n);
  std::mt19937 random(7800 + n);
  unsigned generation = 0;
  auto check = [&] {
    std::size_t k{}, h{}, free = n;
    for (unsigned i = 0; i < n; ++i) {
      if (reference[i]) {
        ++k;
        h = i + 1;
      } else if (free == n) {
        free = i;
      }
    }
    if (slots.size() != k || slots.extent() != h || slots.dense() != (h == k) ||
        slots.first_free() != free || store.size() != h)
      return false;
    auto verify = [&](auto view) {
      auto it = view.begin();
      for (unsigned i = 0; i < n; ++i) {
        if (!reference[i])
          continue;
        if (it == view.end() || &*it != &store[i] || !*it)
          return false;
        ++it;
      }
      return it == view.end();
    };
    return verify(slots.live(store.data())) &&
           slots.visit(store.data(), [&](auto view) noexcept {
             constexpr bool direct =
                 std::is_same_v<decltype(view),
                                std::span<std::optional<unsigned>>>;
             return direct == (k == h) && verify(view);
           });
  };
  auto toggle = [&](unsigned i) {
    if (reference[i]) {
      store[i].reset();
      slots.erase(i);
      while (!store.empty() && !store.back())
        store.pop_back();
    } else {
      if (store.size() <= i)
        store.resize(i + 1);
      store[i].emplace(++generation);
      slots.insert(i);
    }
    reference[i] = !reference[i];
    return check();
  };
  if (!check())
    return false;
  for (unsigned i = 0; i < n; ++i)
    if (!toggle(i))
      return false;
  if (store.empty() || !store.back())
    return false;
  auto *anchor = &*store.back();
  for (unsigned i = 0; i + 1 < n; ++i)
    if (!toggle(i) || store.empty() || !store.back() ||
        &*store.back() != anchor)
      return false;
  if (!toggle(n - 1))
    return false;
  for (unsigned i = 0; i < 2048; ++i)
    if (!toggle(random() % n))
      return false;
  return true;
}
} // namespace

int main() try {
  register_adaptive_tests();
  using namespace boost::ut;
  "hybrid occupancy differential"_test = [] {
    for (auto n : {1u, 3u, 12u, 32u, 63u, 64u, 65u, 127u, 128u, 129u, 1024u})
      expect(trace(n)) << n;
  };
  "dense hole refill and tail collapse"_test = [] {
    hybrid_slots s(129);
    for (unsigned i = 0; i < 129; ++i)
      s.insert(i);
    expect(s.dense() && s.first_free() == 129);
    for (unsigned i : {63, 64, 127}) {
      s.erase(i);
      expect(!s.dense() && s.first_free() == i && s.extent() == 129);
      s.insert(i);
      expect(s.dense() && s.first_free() == 129);
    }
    s.erase(127);
    s.erase(128);
    expect(s.dense() && s.extent() == 127);
    s.erase(0);
    for (unsigned i = 1; i < 127; ++i)
      s.erase(i);
    expect(s.dense() && s.size() == 0 && s.extent() == 0);
  };
  return cfg<override>.run();
} catch (...) {
  std::fputs("slot model test threw an exception\n", stderr);
  return 1;
}
