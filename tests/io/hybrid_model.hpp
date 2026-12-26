#pragma once

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <ranges>
#include <span>
#include <type_traits>

namespace flow::io::uring {

// Owner-only occupancy, independent of publication and CQE identities.
// A mutation ends the current walk. Callbacks may start a fresh walk.
class hybrid_slots {
  using word = std::uint64_t;
  static constexpr std::size_t width = 64;
  [[maybe_unused]] std::size_t capacity_;
  std::size_t used_words_{};
  std::size_t count_{};
  std::size_t extent_{};
  word local_{};
  std::unique_ptr<word[]> heap_;

  word *data() noexcept { return heap_ ? heap_.get() : &local_; }
  word const *data() const noexcept { return heap_ ? heap_.get() : &local_; }

  template <class T> struct cursor {
    using value_type = std::remove_cv_t<T>;
    using difference_type = std::ptrdiff_t;
    using iterator_category = std::forward_iterator_tag;
    using iterator_concept = std::forward_iterator_tag;

    T *base{};
    word const *bits{};
    std::size_t limit{};
    std::size_t block{};
    word remaining{};

    void seek() noexcept {
      while (block < limit && !(remaining = bits[block]))
        ++block;
    }
    T &operator*() const noexcept {
      if (!bits)
        return base[block];

      return base[block * width + std::countr_zero(remaining)];
    }
    cursor &operator++() noexcept {
      if (!bits) {
        ++block;
        return *this;
      }

      remaining &= remaining - 1;
      if (!remaining) {
        ++block;
        seek();
      }

      return *this;
    }
    cursor operator++(int) noexcept {
      auto old = *this;
      ++*this;

      return old;
    }
    bool operator==(cursor const &) const = default;
  };

public:
  explicit hybrid_slots(std::size_t n)
      : capacity_(n),
        heap_(n > width ? std::make_unique<word[]>(1 + (n - 1) / width)
                        : nullptr) {}

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] std::size_t extent() const noexcept { return extent_; }
  [[nodiscard]] bool dense() const noexcept { return count_ == extent_; }

  // Full returns capacity. Unused bits in the last word are always zero.
  [[nodiscard]] std::size_t first_free() const noexcept {
    if (dense())
      return extent_;

    const auto *bits = data();
    for (std::size_t b = 0; b < used_words_; ++b)
      if (const auto free = ~bits[b])
        return b * width + std::countr_zero(free);

    return used_words_ * width;
  }

  void insert(std::size_t i) noexcept {
    assert(i < capacity_);
    const auto b = i / width;
    const auto mask = word{1} << (i % width);
    assert(!(data()[b] & mask));
    data()[b] |= mask;
    ++count_;

    if (i >= extent_)
      extent_ = i + 1;

    if (b >= used_words_)
      used_words_ = b + 1;
  }
  void erase(std::size_t i) noexcept {
    assert(i < capacity_);
    const auto mask = word{1} << (i % width);
    assert(data()[i / width] & mask);
    data()[i / width] &= ~mask;
    --count_;

    if (i + 1 != extent_)
      return;

    while (used_words_ && !data()[used_words_ - 1])
      --used_words_;

    extent_ = used_words_ ? (used_words_ - 1) * width +
                                std::bit_width(data()[used_words_ - 1])
                          : 0;
  }
  template <class T> [[nodiscard]] auto live(T *base) const noexcept {
    if (dense()) {
      // No holes. Cursor offsets count records directly in this mode.
      return std::ranges::subrange(
          cursor<T>{base, nullptr, extent_, 0, 0},
          cursor<T>{base, nullptr, extent_, extent_, 0});
    }

    cursor<T> last{base, data(), used_words_, used_words_, 0};
    cursor<T> first{base, data(), used_words_, 0, 0};
    first.seek();

    return std::ranges::subrange(first, last);
  }

  // Dispatch once before a hot loop. The callback consumes the view inline.
  template <class T, class F> auto visit(T *base, F fn) const noexcept {
    if (dense())
      return fn(std::span<T>{base, extent_});

    return fn(live(base));
  }
};
} // namespace flow::io::uring
