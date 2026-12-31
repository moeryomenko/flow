#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>

namespace flow::cpu::simd {

// Bit i identifies physical lane i. Raw votes are clipped to the width.
template <std::size_t W>
  requires(W > 0 && W <= 64)
class mask {
  using storage = std::conditional_t<
      (W <= 8), std::uint8_t,
      std::conditional_t<
          (W <= 16), std::uint16_t,
          std::conditional_t<(W <= 32), std::uint32_t, std::uint64_t>>>;

  static constexpr std::uint64_t low(std::size_t n) noexcept {
    return n >= 64 ? ~std::uint64_t{} : (std::uint64_t{1} << n) - 1;
  }

  storage value_{};

public:
  constexpr mask() noexcept = default;
  constexpr explicit mask(std::uint64_t votes) noexcept
      : value_(static_cast<storage>(votes & low(W))) {}

  [[nodiscard]] static constexpr mask prefix(std::size_t n) noexcept {
    return mask{low(n)};
  }

  [[nodiscard]] constexpr std::uint64_t bits() const noexcept { return value_; }

  [[nodiscard]] constexpr bool test(std::size_t lane) const noexcept {
    return lane < W && ((bits() >> lane) & 1U) != 0;
  }

  [[nodiscard]] constexpr std::size_t count() const noexcept {
    return static_cast<std::size_t>(std::popcount(bits()));
  }

  // Exclusive rank. An index at or beyond W gives the total count.
  [[nodiscard]] constexpr std::size_t rank(std::size_t lane) const noexcept {
    return static_cast<std::size_t>(std::popcount(bits() & low(lane)));
  }

  [[nodiscard]] constexpr bool
  any(mask participants = prefix(W)) const noexcept {
    return (bits() & participants.bits()) != 0;
  }

  [[nodiscard]] constexpr bool
  all(mask participants = prefix(W)) const noexcept {
    return (bits() & participants.bits()) == participants.bits();
  }

  friend constexpr bool operator==(mask, mask) noexcept = default;

  friend constexpr mask operator&(mask a, mask b) noexcept {
    return mask{a.bits() & b.bits()};
  }

  friend constexpr mask operator|(mask a, mask b) noexcept {
    return mask{a.bits() | b.bits()};
  }

  friend constexpr mask operator~(mask a) noexcept { return mask{~a.bits()}; }
};

template <std::size_t W>
[[nodiscard]] constexpr mask<W>
ballot(mask<W> participants, std::array<bool, W> const &votes) noexcept {
  std::uint64_t bits{};
  for (std::size_t i = 0; i < W; ++i)
    if (participants.test(i) && votes[i])
      bits |= std::uint64_t{1} << i;

  return mask<W>{bits};
}

namespace detail {
template <class T>
concept element =
    (std::is_arithmetic_v<T> || std::is_enum_v<T>) && !std::is_volatile_v<T>;
} // namespace detail

template <std::size_t W, detail::element T>
[[nodiscard]] constexpr auto select(mask<W> left, std::array<T, W> const &a,
                                    std::array<T, W> const &b) noexcept {
  std::array<std::remove_const_t<T>, W> result{};
  for (std::size_t i = 0; i < W; ++i)
    result[i] = left.test(i) ? a[i] : b[i];

  return result;
}

template <std::size_t W, detail::element T>
[[nodiscard]] constexpr auto
compress(mask<W> active, std::array<T, W> const &values,
         std::type_identity_t<T> fill = {}) noexcept {
  std::array<std::remove_const_t<T>, W> result{};
  result.fill(fill);

  std::size_t next{};
  for (std::size_t i = 0; i < W; ++i)
    if (active.test(i))
      result[next++] = values[i];

  return result;
}

template <std::size_t W, detail::element T>
[[nodiscard]] constexpr auto
expand(mask<W> active, std::array<T, W> const &dense,
       std::type_identity_t<T> fill = {}) noexcept {
  std::array<std::remove_const_t<T>, W> result{};

  std::size_t next{};
  for (std::size_t i = 0; i < W; ++i)
    result[i] = active.test(i) ? dense[next++] : fill;

  return result;
}

template <class T, std::size_t W> struct read_result {
  std::array<T, W> values{};
  mask<W> valid{};
};

// A read borrows only the supplied span for this call. Inactive and
// out-of-range lanes return fill with a clear valid bit.
template <std::size_t W, detail::element T, std::size_t N>
[[nodiscard]] constexpr auto
masked_load(mask<W> active, std::span<T, N> source,
            std::remove_const_t<T> fill = {}) noexcept {
  read_result<std::remove_const_t<T>, W> result{};

  result.valid = active & mask<W>::prefix(source.size());
  for (std::size_t i = 0; i < W; ++i)
    result.values[i] = result.valid.test(i) ? source[i] : fill;

  return result;
}

template <std::size_t W, detail::element T, std::size_t N, std::integral Index>
[[nodiscard]] constexpr auto
gather_checked(mask<W> active, std::span<T, N> source,
               std::array<Index, W> const &indices,
               std::remove_const_t<T> fill = {}) noexcept {
  read_result<std::remove_const_t<T>, W> result{};
  result.values.fill(fill);

  std::uint64_t valid{};
  for (std::size_t i = 0; i < W; ++i) {
    if (!active.test(i))
      continue;

    auto const index = indices[i];
    if constexpr (std::is_signed_v<Index>)
      if (index < 0)
        continue;

    if (static_cast<std::uintmax_t>(index) >= source.size())
      continue;

    result.values[i] = source[static_cast<std::size_t>(index)];
    valid |= std::uint64_t{1} << i;
  }

  result.valid = mask<W>{valid};

  return result;
}

// A deterministic fold. No implicit reassociation or operation on inactive
// lanes. The accumulator is local to the caller, including across tiles.
template <std::size_t W, detail::element T, detail::element A, class Map,
          class Combine>
  requires(!std::is_const_v<A> &&
           requires(Map &map, Combine &combine, T const &x, A const &a) {
             { combine(a, map(x)) } noexcept -> std::same_as<A>;
           })
[[nodiscard]] constexpr A
transform_reduce(mask<W> active, std::array<T, W> const &values, A initial,
                 Map &&map, Combine &&combine) noexcept {
  for (std::size_t i = 0; i < W; ++i)
    if (active.test(i))
      initial = combine(std::as_const(initial), map(values[i]));

  return initial;
}

enum class mode { fixed, refill };

// One owner advances this cursor. The caller retains independent state arrays
// across rounds, initializing only fresh slots. No storage is allocated.
template <std::size_t W, mode Policy = mode::fixed> class batch {
  static_assert(Policy == mode::fixed || Policy == mode::refill);

public:
  struct group {
    std::array<std::size_t, W> ids{};
    mask<W> active{};
    mask<W> fresh{};
  };

  constexpr explicit batch(std::size_t count) noexcept : count_(count) {}

  // Step returns completed lanes. True from advance means work remains.
  // A round consumes one unit of budget even if no lane completes.
  template <class Step>
    requires requires(Step &step, group const &g) {
      { step(g) } noexcept -> std::same_as<mask<W>>;
    }
  [[nodiscard]] constexpr bool advance(std::size_t rounds,
                                       Step &&step) noexcept {
    while (rounds != 0 && pending()) {
      fill();
      auto const completed = step(std::as_const(lanes_));
      lanes_.active = lanes_.active & ~completed;
      --rounds;
    }

    return pending();
  }

private:
  [[nodiscard]] constexpr bool pending() const noexcept {
    return next_ != count_ || lanes_.active.any();
  }

  constexpr void fill() noexcept {
    lanes_.fresh = {};
    if (next_ == count_ || (Policy == mode::fixed && lanes_.active.any()))
      return;

    auto vacancies = (~lanes_.active).bits();
    while (vacancies != 0 && next_ != count_) {
      auto const i = static_cast<std::size_t>(std::countr_zero(vacancies));
      lanes_.ids[i] = next_++;
      lanes_.fresh = lanes_.fresh | mask<W>{std::uint64_t{1} << i};
      vacancies &= vacancies - 1;
    }

    lanes_.active = lanes_.active | lanes_.fresh;
  }

  std::size_t count_;
  std::size_t next_{};
  group lanes_{};
};

} // namespace flow::cpu::simd
