#pragma once

#include "hybrid_model.hpp"
#include <algorithm>

namespace flow::io::uring {

// No clock, shared state or reader-side writes. Mode affects only loops
// explicitly prepared to see holes. False is the experimental control.
template <bool Hysteresis = true> class adaptive_index {
  hybrid_slots slots_;
  unsigned reversals_{}; // Q8 EMA of insert/erase direction changes
  bool inserting_{};
  bool bitmap_{};

  // ceil/floor are unnecessary: compare the fractional remainders exactly.
  // Dividing H first avoids overflow even for a size_t-wide extent.
  int compare(unsigned edge) const noexcept {
    const auto k = size();
    const auto h = extent();

    const auto whole = (h / 1024) * edge;
    if (k < whole)
      return -1;
    if (k - whole >= 1024)
      return 1;

    const auto a = (k - whole) * 1024;

    const auto b = (h % 1024) * edge;

    return (a > b) - (a < b);
  }

  void observe(bool adding) noexcept {
    if (!size()) {
      bitmap_ = inserting_ = false;
      reversals_ = 0;

      return;
    }
    if (!adding || size() != 1)
      reversals_ =
          (7 * reversals_ + (adding != inserting_ ? 256u : 0u) + 4) / 8;

    inserting_ = adding;
    const auto t = thresholds();
    if (bitmap_)
      bitmap_ = compare(t.high) < 0;
    else
      bitmap_ = compare(t.low) < (Hysteresis ? 1 : 0);
  }

public:
  struct band {
    unsigned low, high, activity;
  };
  explicit adaptive_index(std::size_t n) : slots_(n) {}
  [[nodiscard]] band thresholds() const noexcept {
    const auto h = static_cast<unsigned>(std::min<std::size_t>(extent(), 256));
    const auto center = 512u + h / 2 - reversals_ / 4;
    const auto gap = Hysteresis ? 64u + reversals_ / 8 : 0u;

    return {center - gap, center + gap, reversals_};
  }
  [[nodiscard]] bool bitmap() const noexcept { return bitmap_; }
  [[nodiscard]] bool dense() const noexcept { return slots_.dense(); }
  [[nodiscard]] std::size_t size() const noexcept { return slots_.size(); }
  [[nodiscard]] std::size_t extent() const noexcept { return slots_.extent(); }
  [[nodiscard]] std::size_t first_free() const noexcept {
    return slots_.first_free();
  }
  void insert(std::size_t i) noexcept {
    slots_.insert(i);
    observe(true);
  }
  void erase(std::size_t i) noexcept {
    slots_.erase(i);
    observe(false);
  }

  // The iterator-only API always yields occupied records, in physical order.
  template <class T> [[nodiscard]] auto live(T *base) const noexcept {
    return slots_.live(base);
  }
  // The callback MUST check occupancy before dereferencing a payload or
  // counting its position. Never retain this view across owner mutations.
  template <class T, class F>
  auto visit_prefix_or_live(T *base, F fn) const noexcept {
    if (!bitmap_)
      return fn(std::span<T>{base, extent()});

    return fn(live(base));
  }
};

using adaptive_slots = adaptive_index<>;
} // namespace flow::io::uring
