#include <flow/cpu/probe-selector.hpp>

#include <boost/ut.hpp>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <type_traits>

namespace {
using boost::ut::expect;
using flow::cpu::probe_policy;
using flow::cpu::probe_selector;
using enum flow::cpu::probe_mode;

struct timing {
  std::uint64_t wall;
  std::uint64_t ts;
};

struct comparison {
  timing a; // fixed
  timing b; // refill
};

constexpr comparison spare{{1000, 100}, {920, 105}};
constexpr comparison equal{{1000, 100}, {1000, 100}};
static_assert(probe_selector::pairs == 8 && probe_selector::dwell == 64);

static_assert(std::is_aggregate_v<probe_policy>);
constexpr probe_policy defaults{};
static_assert(defaults.valid() && defaults.entry_pct == 8 &&
              defaults.exit_pct == 4 && defaults.min_wins == 6 &&
              defaults.dwell == 64 && defaults.ts_guard_pct == 5);
static_assert(probe_policy{1, 40, 5, 8, 0}.valid());
static_assert(probe_policy{40, 1, 8, 256, 5}.valid());
static_assert(!probe_policy{.min_wins = 4}.valid());

// Feed observations in chronological order. Re-reading the decision before
// publication, including on a retry, must not consume a sample.
constexpr bool window(probe_selector &s, comparison first, unsigned n = 8,
                      comparison rest = equal) {
  auto const before = s.incumbent();
  for (unsigned i = 0; i < 16; ++i) {
    auto const cost = i / 2 < n ? first : rest;
    auto const mode = i % 4 == 0 || i % 4 == 3 ? fixed : refill;
    auto const sample = mode == fixed ? cost.a : cost.b;
    if (!s.sampling() || s.incumbent() != before || s.current() != mode ||
        s.current() != mode || !s.observe(sample.wall, sample.ts))
      return false;
  }

  return !s.sampling() && s.current() == s.incumbent();
}

constexpr bool hold(probe_selector &s, unsigned length = 64) {
  auto const before = s.incumbent();
  for (unsigned i = 0; i < length; ++i)
    if (s.sampling() || s.current() != before || s.incumbent() != before ||
        !s.observe(1, 1))
      return false;

  return s.sampling() && s.current() == fixed && s.incumbent() == before;
}

constexpr bool chooses(flow::cpu::probe_mode winner, comparison cost,
                       unsigned wins = 8, comparison rest = equal) {
  probe_selector s{16, 2};
  return window(s, cost, wins, rest) && s.incumbent() == winner;
}

static_assert(chooses(refill, spare, 6));
static_assert(noexcept(probe_selector{64, 16}.observe(1, 1)));

bool disabled(std::size_t count, unsigned hops, probe_policy policy = {}) {
  probe_selector s{count, hops, policy};
  for (unsigned i = 0; i < 240; ++i)
    if (s.current() != fixed || s.incumbent() != fixed || s.sampling() ||
        !s.observe(1, 1))
      return false;

  s.reset();
  return !s.sampling() && !s.observe(1, 2) && !s.sampling();
}

void shapes() {
  expect(disabled(0, 2));
  expect(disabled(15, 64));
  expect(disabled(64, 0));
  expect(disabled(64, 1));
  expect(disabled(64, 65));
  expect(disabled(64, std::numeric_limits<unsigned>::max()));

  probe_selector s{std::numeric_limits<std::size_t>::max(), 64};
  expect(window(s, spare) && hold(s) && s.incumbent() == refill);
}

void policy_bounds() {
  constexpr auto max = std::numeric_limits<unsigned>::max();
  for (auto policy :
       {probe_policy{.entry_pct = 0}, probe_policy{.entry_pct = 41},
        probe_policy{.exit_pct = 0}, probe_policy{.exit_pct = 41},
        probe_policy{.min_wins = 4}, probe_policy{.min_wins = 9},
        probe_policy{.dwell = 7}, probe_policy{.dwell = 257},
        probe_policy{.ts_guard_pct = 6}, probe_policy{.ts_guard_pct = max},
        probe_policy{max, max, max, max, max}}) {
    expect(!policy.valid());
    expect(disabled(16, 2, policy));
  }
}

void custom_windows() {
  constexpr comparison enter{{100, 10}, {99, 10}};
  constexpr comparison leave{{60, 10}, {100, 10}};
  probe_policy policy{1, 40, 5, 8, 0};
  probe_selector s{32, 4, policy};
  policy = {}; // The selector owns its original configuration.

  expect(window(s, enter, 4) && s.incumbent() == fixed && hold(s, 8));
  expect(window(s, enter, 5) && s.incumbent() == refill && hold(s, 8));
  expect(window(s, {{61, 10}, {100, 10}}) && s.incumbent() == refill &&
         hold(s, 8));
  expect(window(s, leave, 4) && s.incumbent() == refill && hold(s, 8));
  expect(window(s, leave, 5) && s.incumbent() == fixed && hold(s, 8));
  expect(window(s, enter) && s.incumbent() == refill && hold(s, 8));
  expect(window(s, {{100, 100}, {99, 99}}) && s.incumbent() == refill &&
         hold(s, 8));
  expect(window(s, {{100, 50}, {99, 51}}) && s.incumbent() == fixed &&
         hold(s, 8));

  probe_selector strict{32, 4, {40, 1, 8, 256, 5}};
  expect(window(strict, {{100, 10}, {61, 10}}) && strict.incumbent() == fixed &&
         hold(strict, 256));
  expect(window(strict, {{100, 10}, {60, 10}}, 7) &&
         strict.incumbent() == fixed && hold(strict, 256));
  expect(window(strict, {{100, 10}, {60, 10}}) &&
         strict.incumbent() == refill && hold(strict, 256));
  expect(window(strict, {{99, 10}, {100, 10}}) && strict.incumbent() == fixed &&
         hold(strict, 256));
}

void policy_reset() {
  probe_selector s{16, 2, {2, 7, 5, 11, 0}};
  constexpr comparison cost{{1000, 100}, {980, 100}};

  expect(window(s, cost, 5) && s.incumbent() == refill);
  s.reset();
  expect(s.sampling() && s.current() == fixed && s.incumbent() == fixed);
  expect(window(s, cost, 5) && s.incumbent() == refill && hold(s, 11));
  expect(s.observe(999, 500) && s.current() == refill);
  expect(!s.observe(0, 0) && s.sampling() && s.incumbent() == fixed);
  expect(window(s, cost, 5) && s.incumbent() == refill && hold(s, 11));
}

void policy_rounding() {
  // Exact integer floors computed independently for the maximum input.
  constexpr auto max = std::numeric_limits<std::uint64_t>::max();
  constexpr std::uint64_t entry = 18'262'276'632'972'456'098ULL; // 99%
  constexpr std::uint64_t exit = 11'068'046'444'225'730'969ULL;  // 60%
  constexpr std::uint64_t peak = 9'500'073'197'960'419'081ULL;
  probe_selector s{64, 16, {1, 40, 8, 10, 3}};

  expect(window(s, {{max, max / 2}, {entry + 1, peak}}) &&
         s.incumbent() == fixed && hold(s, 10));
  expect(window(s, {{max, max / 2}, {entry, peak}}) &&
         s.incumbent() == refill && hold(s, 10));
  expect(window(s, {{exit + 1, 1}, {max, 1}}) && s.incumbent() == refill &&
         hold(s, 10));
  expect(window(s, {{exit, 1}, {max, 1}}) && s.incumbent() == fixed &&
         hold(s, 10));
  expect(window(s, {{max, max}, {entry, entry}}) && s.incumbent() == refill &&
         hold(s, 10));
  // An implementation that adds the guard to the fixed peak would wrap.
  expect(window(s, {{max, max - 1}, {max, max}}) && s.incumbent() == refill &&
         hold(s, 10));
  // 103% of floor(UINT64_MAX / 2) is less than peak + 1.
  expect(window(s, {{max, max / 2}, {entry, peak + 1}}) &&
         s.incumbent() == fixed);
}

void selection() {
  expect(chooses(refill, spare, 6));
  expect(chooses(fixed, spare, 5));
  expect(chooses(fixed, equal));
  expect(chooses(fixed, {{1000, 100}, {921, 100}}));
  expect(chooses(fixed, {{101, 19}, {93, 19}}));
  expect(chooses(refill, {{101, 19}, {92, 19}}));
  expect(chooses(fixed, {{101, 19}, {92, 20}}));

  // Votes, not total time. Two extreme slow observations cannot remove six
  // wins when the worst TS latency is still within the guard.
  expect(chooses(refill, spare, 6, {{1000, 100}, {100000, 100}}));
  expect(chooses(fixed, equal, 7, {{100000, 100}, {1000, 100}}));

  // Compare separate maxima across the full window, including losing pairs.
  expect(chooses(refill, {{1000, 100}, {920, 210}}, 7,
                 {{1000, 200}, {1000, 100}}));
  expect(chooses(fixed, spare, 7, {{1000, 100}, {1000, 106}}));
}

void phases() {
  probe_selector s{64, 16};
  expect(window(s, spare) && s.incumbent() == refill && hold(s));
  expect(window(s, equal) && s.incumbent() == refill && hold(s));
  expect(window(s, {{961, 100}, {1000, 100}}) && s.incumbent() == refill &&
         hold(s));
  constexpr comparison back{{960, 100}, {1000, 100}};
  expect(window(s, back, 5) && s.incumbent() == refill && hold(s));
  expect(window(s, back, 6) && s.incumbent() == fixed && hold(s));
  expect(window(s, spare) && s.incumbent() == refill && hold(s));
  expect(window(s, spare, 7, {{1000, 100}, {920, 106}}) &&
         s.incumbent() == fixed && hold(s));
}

void large_values() {
  constexpr auto max = std::numeric_limits<std::uint64_t>::max();
  constexpr auto u = max / 100;
  expect(chooses(refill, {{100 * u, 20 * u}, {92 * u, 21 * u}}));
  expect(chooses(fixed, {{100 * u, 20 * u}, {92 * u + 1, 21 * u}}));
  expect(chooses(fixed, {{100 * u, 20 * u}, {92 * u, 21 * u + 1}}));
  expect(chooses(refill, {{max, max}, {1, 1}}));

  probe_selector s{16, 64};
  expect(window(s, {{max, max}, {max, max}}) && s.incumbent() == fixed &&
         hold(s));
  expect(window(s, spare) && hold(s));
  expect(window(s, {{96 * u + 1, 1}, {100 * u, 1}}) &&
         s.incumbent() == refill && hold(s));
  expect(window(s, {{96 * u, 1}, {100 * u, 1}}) && s.incumbent() == fixed);
}

bool resets(timing bad, unsigned offset) {
  probe_selector s{64, 16};
  if (!window(s, spare))
    return false;

  for (unsigned i = 0; i < offset; ++i)
    if (!s.observe(1000, 700))
      return false;

  if (s.observe(bad.wall, bad.ts) || s.current() != fixed ||
      s.incumbent() != fixed || !s.sampling() || !window(s, spare) ||
      s.incumbent() != refill)
    return false;

  s.reset();
  return s.incumbent() == fixed && window(s, equal) && s.incumbent() == fixed;
}

void invalid() {
  for (unsigned offset : {0U, 63U, 64U, 65U, 79U}) {
    expect(resets({0, 0}, offset));
    expect(resets({0, 1}, offset));
    expect(resets({1, 0}, offset));
    expect(resets({1, 2}, offset));
  }
}
} // namespace

int main() {
  using namespace boost::ut;
  [[maybe_unused]] suite adaptive = [] {
    "adaptive/policy bounds and lifetime fallback"_test = policy_bounds;
    "adaptive/independent thresholds, votes and dwell"_test = custom_windows;
    "adaptive/explicit and invalid resets retain policy"_test = policy_reset;
    "adaptive/policy percentages on large times"_test = policy_rounding;
    "adaptive/eligibility and fixed fallback"_test = shapes;
    "adaptive/paired wins and TS bounds"_test = selection;
    "adaptive/dwell, hysteresis and TS regression"_test = phases;
    "adaptive/overflow and exact rounding"_test = large_values;
    "adaptive/reset during dwell and partial windows"_test = invalid;
  };

  return cfg<override>.run();
}
