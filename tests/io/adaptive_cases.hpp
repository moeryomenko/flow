#pragma once

#include "adaptive_model.hpp"
#include <boost/ut.hpp>
#include <optional>
#include <random>
#include <vector>

namespace adaptive_test {
using flow::io::uring::adaptive_index;
using flow::io::uring::adaptive_slots;

inline bool differential(unsigned n) {
  adaptive_slots s(n);
  std::vector<std::optional<unsigned>> records(n);
  std::mt19937 gen(26001226 + n);
  unsigned generation{};
  auto flip = [&](unsigned i) {
    auto before = s.bitmap();
    if (records[i]) {
      records[i].reset();
      s.erase(i);
    } else {
      records[i] = ++generation;
      s.insert(i);
    }
    unsigned h{}, k{}, free = n;
    for (unsigned j = 0; j < n; ++j) {
      if (records[j]) {
        ++k;
        h = j + 1;
      } else if (free == n) {
        free = j;
      }
    }
    const auto t = s.thresholds();
    const auto predicted =
        h && (before ? k * 1024 < h * t.high : k * 1024 <= h * t.low);
    if (s.bitmap() != predicted || s.size() != k || s.extent() != h ||
        s.first_free() != free || s.dense() != (h == k))
      return false;
    auto it = s.live(records.data());
    auto p = it.begin();
    for (auto &r : records)
      if (r) {
        if (p == it.end() || &*p != &r || !*p)
          return false;
        ++p;
      }
    if (p != it.end())
      return false;
    // Mirror socket post, including an exhausted service and a hole at 0.
    return s.visit_prefix_or_live(records.data(), [&](auto view) noexcept {
      unsigned index = s.dense() ? h : 0, count{}, positions{};
      auto cursor = it.begin();
      for (auto &r : view) {
        ++positions;
        if (!r)
          continue;
        if (&r == records.data() + index)
          ++index;
        if (cursor == it.end() || &*cursor != &r)
          return false;
        ++cursor;
        ++count;
      }
      return count == k && index == free && positions == (s.bitmap() ? k : h);
    });
  };
  if (!flip(n - 1))
    return false;
  for (unsigned i = 0; i + 1 < n; ++i)
    if (!flip(i))
      return false;
  for (unsigned i = 0; i < 2048; ++i)
    if (!flip(gen() % n))
      return false;
  for (unsigned i = n; i--;)
    if (records[i] && !flip(i))
      return false;
  return !s.bitmap() && !s.thresholds().activity && !s.size();
}

template <class Index> unsigned jitter(bool start_sparse) {
  Index s(128);
  if (start_sparse) {
    s.insert(127);
    for (unsigned i = 0; i < 63; ++i)
      s.insert(i);
  } else {
    for (unsigned i = 0; i < 128; ++i)
      s.insert(i);
    for (unsigned i = 127; i > 64; --i)
      s.erase(i - 1);
  }
  for (unsigned i = 0; i < 128; ++i) {
    s.insert(64);
    s.erase(64);
  }
  if (s.thresholds().activity < 250 || s.bitmap() != start_sparse)
    return 99999;
  if (!start_sparse)
    s.erase(63);
  if (s.bitmap() != start_sparse)
    return 99999;
  unsigned flips{};
  for (unsigned i = 0; i < 8192; ++i) {
    const bool old = s.bitmap();
    if (i % 2)
      s.erase(63);
    else
      s.insert(63);
    flips += old != s.bitmap();
  }
  return flips;
}
} // namespace adaptive_test

inline void register_adaptive_tests() {
  using boost::ut::expect;
  using boost::ut::operator""_test;
  using adaptive_test::adaptive_index;
  using adaptive_test::adaptive_slots;
  using adaptive_test::differential;
  using adaptive_test::jitter;
  "adaptive thresholds include exact equality"_test = [] {
    adaptive_slots s(128);
    for (unsigned i = 0; i < 63; ++i)
      s.insert(i);
    s.insert(127); // 64/128 = 512/1024, zero EMA
    expect(s.thresholds().low == 512u && s.bitmap());
    for (unsigned i = 63; i < 78; ++i)
      s.insert(i);
    expect(s.size() == 79u && s.bitmap());
    s.insert(78); // 80/128 = 640/1024
    expect(s.thresholds().high == 640u && !s.bitmap());
    s.erase(0);
    expect(s.thresholds().activity == 32u && s.thresholds().low == 500u);
  };
  "adaptive jitter retains both paths in the band"_test = [] {
    expect(jitter<adaptive_slots>(true) == 0u);
    expect(jitter<adaptive_slots>(false) == 0u);
    expect(jitter<adaptive_index<false>>(true) == 8192u);
  };
  "one hole does not toggle the path"_test = [] {
    for (unsigned n : {12, 32, 63, 64, 65, 129}) {
      adaptive_slots s(n);
      for (unsigned i = 0; i < n; ++i)
        s.insert(i);
      unsigned bad{};
      for (unsigned i = 0; i < 4096; ++i) {
        const auto j = i % (n - 1);
        s.erase(j);
        bad += s.bitmap() || s.dense() || s.first_free() != j;
        s.insert(j);
        bad += s.bitmap() || !s.dense() || s.first_free() != n;
      }
      expect(bad == 0u) << n;
    }
  };
  "wide sweeps must change paths and recover"_test = [] {
    adaptive_slots s(65);
    s.insert(64);
    unsigned changes{};
    auto mutate = [&](bool add, unsigned i) {
      const auto old = s.bitmap();
      if (add)
        s.insert(i);
      else
        s.erase(i);
      changes += s.bitmap() != old;
    };
    for (unsigned j = 0; j < 256; ++j) {
      for (unsigned i = 0; i < 64; ++i)
        mutate(true, i);
      for (unsigned i = 0; i < 64; ++i)
        mutate(false, i);
    }
    expect(changes == 512u && s.bitmap());
    s.erase(64);
    expect(!s.bitmap() && s.first_free() == 0u && !s.thresholds().activity);
  };
  "adaptive differential order lifetime and first hole"_test = [] {
    for (unsigned n : {1, 3, 12, 32, 63, 64, 65, 127, 128, 129, 1024})
      expect(differential(n)) << n;
  };
}
