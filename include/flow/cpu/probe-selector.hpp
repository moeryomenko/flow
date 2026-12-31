#pragma once

#include <cstddef>
#include <cstdint>

namespace flow::cpu {

enum class probe_mode : std::uint8_t { fixed, refill };

// Whole percentages. Entry and exit are independent, relative to the
// competing mode. The TS guard limits the increase versus fixed.
struct probe_policy {
  unsigned entry_pct = 8;
  unsigned exit_pct = 4;
  unsigned min_wins = 6;
  unsigned dwell = 64;
  unsigned ts_guard_pct = 5;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return entry_pct >= 1 && entry_pct <= 40 && exit_pct >= 1 &&
           exit_pct <= 40 && min_wins >= 5 && min_wins <= 8 && dwell >= 8 &&
           dwell <= 256 && ts_guard_pct <= 5;
  }
};

// One owner, one homogeneous stream, at most one outstanding observation.
// Call current() once per logical operation, including all its retries.
// Observe validated successes only. Reset on stop or error. Reconstruct
// for new shapes or policies. An invalid policy disables sampling.
class probe_selector {
public:
  static constexpr unsigned pairs = 8;
  static constexpr unsigned dwell = probe_policy{}.dwell;

  constexpr probe_selector(std::size_t count, unsigned hops,
                           probe_policy policy = {}) noexcept
      : policy_(policy),
        eligible_(count >= 16 && hops >= 2 && hops <= 64 && policy.valid()) {}

  [[nodiscard]] constexpr probe_mode incumbent() const noexcept {
    return winner_;
  }

  [[nodiscard]] constexpr bool sampling() const noexcept {
    return eligible_ && hold_ == 0;
  }

  [[nodiscard]] constexpr probe_mode current() const noexcept {
    if (!sampling())
      return winner_;
    // Reverse the order of every second pair (ABBA).
    const auto phase = step_ % 4;

    return phase == 0 || phase == 3 ? probe_mode::fixed : probe_mode::refill;
  }

  constexpr void reset() noexcept {
    clear_window();

    winner_ = probe_mode::fixed;
    hold_ = 0;
  }

  // Durations have the same origin. Avoid multiplying uint64_t times by 100.
  [[nodiscard]] constexpr bool observe(std::uint64_t wall_ns,
                                       std::uint64_t ts_ns) noexcept {
    if (!ts_ns || ts_ns > wall_ns) {
      reset();
      return false;
    }

    if (!eligible_)
      return true;

    if (hold_) {
      --hold_;
      return true;
    }

    const bool fixed = current() == probe_mode::fixed;
    auto &peak = fixed ? fixed_peak_ : refill_peak_;

    if (ts_ns > peak)
      peak = ts_ns;

    if ((step_ & 1U) == 0) {
      first_ = wall_ns;
    } else {
      auto const a = fixed ? wall_ns : first_;

      auto const b = fixed ? first_ : wall_ns;
      if (b <= percent(a, 100 - policy_.entry_pct))
        ++refill_wins_;
      if (a <= percent(b, 100 - policy_.exit_pct))
        ++fixed_wins_;
    }
    if (++step_ == 2 * pairs) {
      // A local spike guard. Population p99 belongs to offline validation.
      const bool ts_regression = refill_peak_ > fixed_peak_ &&
                                 refill_peak_ - fixed_peak_ >
                                     percent(fixed_peak_, policy_.ts_guard_pct);
      if (ts_regression || fixed_wins_ >= policy_.min_wins)
        winner_ = probe_mode::fixed;
      else if (refill_wins_ >= policy_.min_wins)
        winner_ = probe_mode::refill;

      hold_ = policy_.dwell;

      clear_window();
    }

    return true;
  }

private:
  // floor(x * p / 100) for p <= 100, including x == UINT64_MAX.
  static constexpr std::uint64_t percent(std::uint64_t x, unsigned p) noexcept {
    return (x / 100) * p + ((x % 100) * p) / 100;
  }

  constexpr void clear_window() noexcept {
    step_ = fixed_wins_ = refill_wins_ = 0;
    first_ = fixed_peak_ = refill_peak_ = 0;
  }

  std::uint64_t first_{};
  std::uint64_t fixed_peak_{};
  std::uint64_t refill_peak_{};
  unsigned hold_{};
  unsigned step_{};
  unsigned fixed_wins_{};
  unsigned refill_wins_{};
  probe_policy policy_;
  bool eligible_;
  probe_mode winner_{probe_mode::fixed};
};

} // namespace flow::cpu
