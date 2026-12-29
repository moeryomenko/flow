#pragma once

#include <flow/detail/execution/sequence-composition.hpp>

namespace flow::execution {

// Range overloads own their decayed range. Views can still borrow their base.
template <std::ranges::forward_range R, class Pred>
auto filter_each(R range, Pred pred) {
  return execution::iterate(
      std::views::filter(std::move(range), std::move(pred)));
}
template <std::ranges::forward_range R> auto take(R range, std::size_t n) {
  using D = std::ranges::range_difference_t<R>;
  if (!std::in_range<D>(n))
    throw std::length_error("take count");

  return execution::iterate(
      std::views::take(std::move(range), static_cast<D>(n)));
}
template <std::ranges::forward_range R, class Pred>
auto take_until(R range, Pred pred) {
  return execution::iterate(
      std::views::take_while(std::move(range), std::not_fn(std::move(pred))));
}
} // namespace flow::execution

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

// Skip offers complete inline. A local break uses the existing stopped
// drain path and is translated only at the subscription boundary.
template <class Ack> struct optional_ack {
  using sender_concept = sender_tag;
  std::optional<Ack> ack;
  bool stop;
  template <class Self, class E>
    requires sender_in<Ack, E>
  static consteval auto get_completion_signatures() {
    return merge_signatures<
        completion_signatures_of_t<Ack, E>,
        completion_signatures<set_value_t(), set_stopped_t()>>{};
  }
  template <class R> struct operation {
    using operation_state_concept = operation_state_tag;
    std::optional<R> direct;
    std::optional<connect_result_t<Ack, R>> inner;
    bool stop;
    operation(optional_ack &&s, R &&r) : stop(s.stop) {
      if (s.ack)
        inner.emplace(emplace_operation{[&] {
          return execution::connect(std::move(*s.ack), std::move(r));
        }});
      else
        direct.emplace(std::move(r));
    }
    operation(operation &&) = delete;
    void start() & noexcept {
      if (inner)
        execution::start(*inner);
      else if (stop)
        execution::set_stopped(std::move(*direct));
      else
        execution::set_value(std::move(*direct));
    }
  };
  template <receiver R>
    requires sender_to<Ack, R>
  auto connect(R r) && {
    return operation<R>(std::move(*this), std::move(r));
  }
};
template <class... V>
using materialized =
    decltype(execution::just(std::declval<std::decay_t<V>>()...));
template <class E, class List> struct materialized_items;
template <class E, class... I> struct materialized_items<E, item_types<I...>> {
  using type = rebind_t<
      item_types,
      typename concatenate<gather_t<
          set_value_t, materialized,
          completion_signatures_of_t<I, consumption_env<E>>>...>::type>;
};

template <class P, class Sig> inline constexpr bool valid_selection = true;
template <class P, class... V>
inline constexpr bool valid_selection<P, set_value_t(V...)> =
    std::predicate<P &, const std::decay_t<V> &...>;
template <class P, class... Sig>
consteval bool selectable(completion_signatures<Sig...>) {
  return (valid_selection<P, Sig> && ...);
}
template <class P, class E, class... I>
consteval bool selectable(item_types<I...>) {
  return (selectable<P>(completion_signatures_of_t<I, consumption_env<E>>{}) &&
          ...);
}
struct count_limit {
  std::size_t remaining;
};
template <class R, class Pred, bool Until> struct select_receiver {
  using receiver_concept = receiver_tag;
  R target;
  Pred pred;
  bool local{};
  decltype(auto) get_env() const noexcept { return execution::get_env(target); }
  bool stopped() const noexcept {
    return execution::get_stop_token(get_env()).stop_requested();
  }
  template <sender I> auto set_next(I item) {
    if constexpr (std::same_as<Pred, count_limit>) {
      auto ack = execution::set_next(target, std::move(item));

      return execution::let_value(std::move(ack), [this] {
        local = !--pred.remaining;
        return optional_ack<decltype(execution::just())>{{}, local};
      });
    } else {
      return execution::let_value(std::move(item), [this](auto &...v) {
        using A = acknowledgement_t<materialized<decltype(v)...>, R>;

        using result = optional_ack<A>;
        if (stopped())
          return result{{}, true};

        const bool match = std::invoke(pred, std::as_const(v)...);
        if (stopped())
          return result{{}, true};
        if (match == Until) {
          local = Until;
          return result{{}, Until};
        }

        return result{
            execution::set_next(target, execution::just(std::move(v)...)),
            false};
      });
    }
  }
  void set_value() && noexcept { execution::set_value(std::move(target)); }
  void set_stopped() && noexcept {
    if (local && !stopped())
      execution::set_value(std::move(target));
    else
      execution::set_stopped(std::move(target));
  }
  template <class T>
    requires std::invocable<set_error_t, R, T>
  void set_error(T &&e) && noexcept {
    execution::set_error(std::move(target), std::forward<T>(e));
  }
};

template <class S, class Pred, bool Until> struct selection {
  using sequence_sender_concept = sequence_sender_tag;
  S source;
  Pred pred;
  template <class E>
  using item_types_for = typename std::conditional_t<
      std::same_as<Pred, count_limit>,
      std::type_identity<item_types_of_t<S, E>>,
      materialized_items<E, item_types_of_t<S, E>>>::type;
  template <class R> struct operation {
    using operation_state_concept = operation_state_tag;
    using child = select_receiver<R, Pred, Until>;
    std::optional<R> empty;
    std::optional<std::invoke_result_t<subscribe_t, S, child>> op;
    operation(selection &&s, R &&r) {
      if constexpr (std::same_as<Pred, count_limit>) {
        if (!s.pred.remaining) {
          empty.emplace(std::move(r));
          return;
        }
      }

      op.emplace(emplace_operation{[&] {
        return execution::subscribe(std::move(s.source),
                                    child{std::move(r), std::move(s.pred)});
      }});
    }
    operation(operation &&) = delete;
    void start() & noexcept {
      if (op)
        execution::start(*op);
      else if (execution::get_stop_token(execution::get_env(*empty))
                   .stop_requested())
        execution::set_stopped(std::move(*empty));
      else
        execution::set_value(std::move(*empty));
    }
  };
  template <sequence_receiver R>
    requires(std::same_as<Pred, count_limit> ||
             selectable<Pred, env_of_t<R>>(
                 item_types_of_t<S, env_of_t<R>>{})) &&
            std::invocable<subscribe_t, S, select_receiver<R, Pred, Until>>
  auto subscribe(R r) && {
    return operation<R>(std::move(*this), std::move(r));
  }
};
// A predicate starts the original item before it can materialize its
// values. Errors on that path are still terminal causes of the sequence.
template <class E, class Items> struct selected_errors;
template <class E, class... I> struct selected_errors<E, item_types<I...>> {
  using type = typename concatenate<
      gather_t<set_error_t, std::decay_t,
               completion_signatures_of_t<I, consumption_env<E>>>...>::type;
};
template <class S, class P, bool Until>
inline constexpr bool nested_ack<selection<S, P, Until>> = nested_ack<S>;
template <class S, class P, bool Until, class E>
struct sequence_errors<selection<S, P, Until>, E> {
  using type = typename concatenate<
      typename sequence_errors<S, E>::type,
      ack_errors<S, typename selected_errors<E, item_types_of_t<S, E>>::type>>::
      type;
};
} // namespace detail

inline auto empty_sequence() { return detail::empty_source{}; }
template <sequence_sender S, class P> auto filter_each(S source, P pred) {
  return detail::selection<S, P, false>{std::move(source), std::move(pred)};
}
template <sequence_sender S, class P> auto take_until(S source, P pred) {
  return detail::selection<S, P, true>{std::move(source), std::move(pred)};
}
template <sequence_sender S> auto take(S source, std::size_t count) {
  return detail::selection<S, detail::count_limit, false>{std::move(source),
                                                          {count}};
}
inline auto take(std::size_t count) {
  return detail::sequence_closure{[count](auto source) {
    return execution::take(std::move(source), count);
  }};
}
template <class F> auto filter_each(F fn) {
  return detail::sequence_closure{[f = std::move(fn)](auto source) mutable {
    return execution::filter_each(std::move(source), std::move(f));
  }};
}
template <class F> auto take_until(F fn) {
  return detail::sequence_closure{[f = std::move(fn)](auto source) mutable {
    return execution::take_until(std::move(source), std::move(f));
  }};
}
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

namespace flow::execution {
template <detail::lowerable S, class F, class Process, class... Options>
  requires sequence_sender<S> &&
           sender<std::invoke_result_t<
               F &, typename detail::lower_sequence<S>::item &>>
auto bounded_transform(S source, F map, Process process, Options... opts) {
  auto adapted = execution::adapt_each(
      std::move(source), [fn = std::move(map)](auto item) {
        return execution::let_value(std::move(item), F(fn));
      });

  return execution::bounded_consume(std::move(adapted), std::move(process),
                                    std::move(opts)...);
}

template <detail::lowerable S, class Process, detail::consumption_owner Acc,
          class Reduce>
auto bounded_reduce(S source, Process prepare, Acc &&initial, Reduce reduce,
                    std::size_t limit) {
  detail::validate_consumption(consumption_limits{limit});

  return execution::let_value(
      execution::just(std::move(initial)),
      [source = std::move(source), prepare = std::move(prepare),
       reduce = std::move(reduce), limit](Acc &value) mutable {
        auto work =
            execution::bounded_reduce(std::move(source), std::move(prepare),
                                      value, std::move(reduce), limit);

        return execution::then(
            std::move(work),
            [&value](consumption_report) noexcept { return std::move(value); });
      });
}
} // namespace flow::execution
