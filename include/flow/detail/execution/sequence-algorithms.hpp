#pragma once

#include <flow/detail/execution/sequence-composition.hpp>

namespace flow::execution {
namespace detail {
template <class F> struct sequence_closure {
  F fn;
  template <sequence_sender S>
    requires std::invocable<F, S>
  friend auto operator|(S source, sequence_closure c) {
    return std::invoke(std::move(c.fn), std::move(source));
  }
};

struct empty_source {
  using sequence_sender_concept = sequence_sender_tag;
  template <class> using item_types_for = item_types<>;
  template <sequence_receiver R> auto subscribe(R r) && {
    return admission_gate{}.connect(std::move(r));
  }
};
} // namespace detail

inline auto empty_sequence() { return detail::empty_source{}; }
template <class F> auto adapt_each(F fn) {
  return detail::sequence_closure{[f = std::move(fn)](auto source) mutable {
    return execution::adapt_each(std::move(source), std::move(f));
  }};
}
template <class F> auto transform_each(F fn) {
  return detail::sequence_closure{[f = std::move(fn)](auto source) mutable {
    return execution::transform_each(std::move(source), std::move(f));
  }};
}
} // namespace flow::execution
