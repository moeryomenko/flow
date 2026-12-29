#pragma once

#include <chrono>
#include <flow/detail/execution/sequence-batches.hpp>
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

template <std::ranges::forward_range R>
  requires std::ranges::viewable_range<R> &&
           std::constructible_from<std::ranges::range_value_t<R>,
                                   std::ranges::range_reference_t<R>>
auto window(R range, std::size_t width, std::size_t stride = 1,
            bool partial = false) {
  using cursor = detail::batch_cursor<R>;

  return execution::from_next<typename cursor::value_type>(
      [c = cursor(std::move(range), width, stride, partial)]() mutable {
        return execution::just(c.read());
      });
}
template <std::ranges::forward_range R>
  requires std::ranges::viewable_range<R> &&
           std::constructible_from<std::ranges::range_value_t<R>,
                                   std::ranges::range_reference_t<R>>
auto batch(R range, std::size_t width) {
  return execution::window(std::move(range), width, width, true);
}

namespace detail {
template <std::size_t N, class Factory> auto attempt_sequence_item(Factory &f) {
  if constexpr (N == 1) {
    return std::invoke(f);
  } else {
    return execution::let_error(std::invoke(f), [&f](auto &) {
      return attempt_sequence_item<N - 1>(f);
    });
  }
}
template <class Sch, class D, class N> struct paced_factory {
  Sch scheduler;
  D delay;
  N next;
  auto operator()() & {
    auto wait = execution::then(std::as_const(scheduler).schedule_after(delay),
                                []() noexcept {});

    return execution::let_value(std::move(wait),
                                [this] { return admitted_pull(next); });
  }
};
} // namespace detail

// N includes the initial attempt. A stopped operation is never retried.
template <std::size_t N, class Factory>
  requires(N > 0) && std::invocable<Factory &> &&
          sender<std::invoke_result_t<Factory &>>
auto retry(Factory f) {
  return execution::let_value(
      execution::just(std::move(f)), [](Factory &factory) {
        return detail::attempt_sequence_item<N>(factory);
      });
}

// Fixed minimum delay before each serialized pull, including the first.
// A separate source has a separate clock. The scheduler owns the timer.
template <scheduler Sch, class Rep, class Period, class Next>
  requires requires(const Sch &s, std::chrono::duration<Rep, Period> d) {
    { s.schedule_after(d) } -> sender;
  }
auto rate_limit(Sch scheduler, std::chrono::duration<Rep, Period> delay,
                Next next) {
  if (!(delay > decltype(delay)::zero()))
    throw std::invalid_argument("positive interval required");

  return detail::paced_factory<Sch, decltype(delay), Next>{
      std::move(scheduler), delay, std::move(next)};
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
template <class S, class P, bool Until, class E, class List>
struct sequence_ack_errors<selection<S, P, Until>, E, List>
    : sequence_ack_errors<S, E, List> {};
template <class S, class P, bool Until, class E>
struct direct_errors<selection<S, P, Until>, E> : direct_errors<S, E> {};
template <class S, class P, bool Until, class E>
struct sequence_errors<selection<S, P, Until>, E> {
  using type = typename concatenate<
      typename sequence_errors<S, E>::type,
      typename sequence_ack_errors<
          S, E, typename selected_errors<E, item_types_of_t<S, E>>::type>::
          type>::type;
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

namespace detail {
template <class S, class State> struct window_source {
  using sequence_sender_concept = sequence_sender_tag;
  using value = typename State::value;
  template <class> using item_types_for = item_types<materialized<value>>;
  S source;
  State initial;
  template <class R> struct operation {
    using operation_state_concept = operation_state_tag;
    R target;
    State state;
    using work = decltype(std::declval<State &>().consume(std::declval<S>(),
                                                          std::declval<R &>()));
    connect_result_t<work, sequence_terminal<R>> inner;
    operation(window_source &&s, R &&r)
        : target(std::move(r)), state(std::move(s.initial)),
          inner(execution::connect(state.consume(std::move(s.source), target),
                                   sequence_terminal<R>{&target})) {}
    operation(operation &&) = delete;
    void start() & noexcept { execution::start(inner); }
  };
  template <sequence_receiver R>
    requires std::invocable<set_next_t, R &, materialized<value>>
  auto subscribe(R r) && {
    return operation<R>(std::move(*this), std::move(r));
  }
};
template <class S, class State, class E>
struct sequence_errors<window_source<S, State>, E> : sequence_errors<S, E> {};
template <class T> struct prefetch {
  using value = T;
  std::size_t capacity;
  template <class S, class R> auto consume(S source, R &target) {
    return execution::buffer(
        std::move(source),
        [&target](T &item, std::size_t) {
          return execution::set_next(target, execution::just(std::move(item)));
        },
        capacity);
  }
};
template <class T> struct grouping {
  using value = std::vector<T>;
  std::size_t width, stride;
  bool partial;
  std::size_t skip{};
  value items{};

  value extract() {
    if (stride >= items.size()) {
      skip = stride - items.size();
      return std::exchange(items, {});
    }
    if constexpr (std::copy_constructible<T>) {
      value output = std::move(items);
      items = value(output.begin() +
                        static_cast<typename value::difference_type>(stride),
                    output.end());

      return output;
    } else
      std::terminate();
  }

  template <class S, class R> auto consume(S source, R &target) {
    using ack = acknowledgement_t<materialized<value>, R>;

    auto full = execution::bounded_consume(
        std::move(source),
        [this, &target](T &v, std::size_t) -> optional_ack<ack> {
          if (skip) {
            --skip;
            return {{}, false};
          }

          items.push_back(std::move(v));
          if (items.size() != width)
            return {{}, false};

          return {execution::set_next(target, execution::just(extract())),
                  false};
        },
        1u);
    // Only successful EOF enters this phase. Reuse the same serial pump
    // for the remaining overlapping windows, including delayed ACKs.
    return execution::let_value(
        std::move(full), [this, &target](consumption_report &) {
          auto next = [this] {
            std::optional<value> tail;
            if (partial && !items.empty())
              tail.emplace(extract());

            return execution::just(std::move(tail));
          };

          return execution::bounded_consume<value>(
              std::move(next), offer_item<value, R>{&target}, 1u);
        });
  }
};
} // namespace detail
template <detail::lowerable S> auto buffer(S source, std::size_t capacity) {
  detail::validate_consumption(consumption_limits{capacity});

  using state = detail::prefetch<typename detail::lower_sequence<S>::item>;

  return detail::window_source<S, state>{std::move(source), {capacity}};
}
template <detail::lowerable S>
auto window(S source, std::size_t width, std::size_t stride = 1,
            bool partial = false,
            std::size_t bytes = std::numeric_limits<std::size_t>::max()) {
  using T = typename detail::lower_sequence<S>::item;
  if (!width || !stride || (stride < width && !std::copy_constructible<T>))
    throw std::invalid_argument("invalid sequence window");
  if (width > bytes / sizeof(T) ||
      (stride < width && width - stride > bytes / sizeof(T) - width))
    throw std::length_error("sequence window exceeds payload budget");

  return detail::window_source<S, detail::grouping<T>>{
      std::move(source), {width, stride, partial}};
}
template <detail::lowerable S>
auto batch(S source, std::size_t width, bool partial = true,
           std::size_t bytes = std::numeric_limits<std::size_t>::max()) {
  return execution::window(std::move(source), width, width, partial, bytes);
}
} // namespace flow::execution

namespace flow::execution {
// An error classifier is mandatory. Only the producer can know whether
// a failed attempt can safely be replayed.
template <detail::consumption_owner T, class Factory, class Safe, class Delay>
auto retry(std::size_t attempts, Factory factory, Safe replayable,
           Delay backoff) {
  if (!attempts)
    throw std::invalid_argument("empty retry budget");

  return execution::let_value(
      execution::just(std::optional<T>{}),
      [attempts, f = std::move(factory), safe = std::move(replayable),
       delay = std::move(backoff)](std::optional<T> &result) mutable {
        auto next = [&result] {
          std::optional<int> ticket;
          if (!result)
            ticket.emplace();

          return execution::just(ticket);
        };
        auto process = [&result, &f, &safe, &delay,
                        attempts](int &, std::size_t index) {
          auto work = execution::then(std::invoke(f), [&result](T v) noexcept {
            result.emplace(std::move(v));
          });

          return execution::let_error(std::move(work), [&safe, &delay, index,
                                                        attempts](auto &error) {
            using failure = decltype(execution::just_error(std::move(error)));

            detail::optional_ack<failure> decision{{}, false};
            if (index + 1 >= attempts ||
                !std::invoke(safe, std::as_const(error)))
              decision.ack.emplace(execution::just_error(std::move(error)));

            return execution::let_value(std::move(decision), [&delay, index] {
              return std::invoke(delay, index + 1);
            });
          });
        };
        auto pump = execution::bounded_consume<int>(std::move(next),
                                                    std::move(process), 1);

        return execution::then(std::move(pump),
                               [&result](consumption_report) noexcept {
                                 return std::move(result.value());
                               });
      });
}

template <class Duration> class rate_quota {
  using rep = typename Duration::rep;
  static_assert(std::signed_integral<rep>);
  std::mutex mutex_;
  Duration interval_;
  Duration allowance_;
  Duration next_{};

public:
  explicit rate_quota(Duration interval, std::size_t burst = 1)
      : interval_(interval) {
    if (interval <= Duration::zero() || !burst ||
        std::cmp_greater(burst - 1, Duration::max().count() / interval.count()))
      throw std::invalid_argument("invalid rate quota");

    allowance_ = interval * static_cast<rep>(burst - 1);
  }
  Duration reserve(Duration now) {
    std::lock_guard lock(mutex_);
    if (now < Duration::zero())
      throw std::invalid_argument("negative clock");

    auto due = std::max(next_, now);
    if (due > Duration::max() - interval_)
      throw std::overflow_error("rate quota clock");

    next_ = due + interval_;

    return std::max(Duration::zero(), due - now - allowance_);
  }
};

template <scheduler Sch, class Duration, class Next>
auto rate_limit(Sch scheduler, rate_quota<Duration> &quota, Next next) {
  return [s = std::move(scheduler), &quota, f = std::move(next)]() mutable {
    auto wait = quota.reserve(std::as_const(s).now().time_since_epoch());

    using timer = decltype(std::as_const(s).schedule_after(wait));

    detail::optional_ack<timer> gate{{}, false};
    if (wait != Duration::zero())
      gate.ack.emplace(std::as_const(s).schedule_after(wait));

    return execution::let_value(std::move(gate),
                                [&f] { return detail::admitted_pull(f); });
  };
}
} // namespace flow::execution
