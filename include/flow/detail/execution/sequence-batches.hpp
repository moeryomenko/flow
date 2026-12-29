#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace flow::execution::detail {
// Cursor is initialized only after the factory reaches its stable address.
// Partial windows are explicit. No sentinel or iterator survives a move of
// an active operation. Processing a batch never borrows elements of R.
template <std::ranges::forward_range R> class batch_cursor {
  R range_;
  std::size_t width_, stride_;
  bool partial_;
  std::optional<std::ranges::iterator_t<R>> first_;

public:
  using value_type = std::vector<std::ranges::range_value_t<R>>;
  batch_cursor(R range, std::size_t width, std::size_t stride, bool partial)
      : range_(std::move(range)), width_(width), stride_(stride),
        partial_(partial) {
    if (!width_ || !stride_)
      throw std::invalid_argument("positive width and stride required");
  }
  std::optional<value_type> read() & {
    if (!first_)
      first_.emplace(std::ranges::begin(range_));

    auto end = std::ranges::end(range_);
    if (*first_ == end)
      return {};

    value_type result;

    auto scan = *first_;
    while (scan != end && result.size() < width_) {
      result.emplace_back(*scan);
      ++scan;
    }
    if (result.size() != width_ && !partial_) {
      *first_ = scan;
      return {};
    }
    for (std::size_t i = 0; i < stride_ && *first_ != end; ++i)
      ++*first_;

    return result;
  }
};
} // namespace flow::execution::detail
