#pragma once

#include <flow/detail/execution/sequence.hpp>

#include <limits>
#include <ranges>
#include <tuple>

namespace flow::execution {

template <class... S> struct item_types {};

template <sequence_sender S, std::move_constructible A>
  requires std::is_nothrow_move_constructible_v<A>
auto adapt_each(S source, A adaptor) {
  return detail::mapped_sequence<S, A>{std::move(source), std::move(adaptor)};
}

// Custom sources may expose a list parameterized by the receiver environment.
template <class S, class E, class = void> struct sequence_traits {};
template <class S, class E>
struct sequence_traits<S, E,
                       std::void_t<typename S::template item_types_for<E>>> {
  using type = typename S::template item_types_for<E>;
};
template <class S, class E>
struct sequence_traits<detail::single_sequence<S>, E> {
  using type = item_types<S>;
};
template <class Item, class Next, class E>
struct sequence_traits<detail::pull_sequence<Item, Next>, E> {
  using type = item_types<decltype(execution::just(std::declval<Item>()))>;
};

namespace detail {
template <class List, class E> struct checked_items {};
template <class E, class... Items>
  requires(sender_in<Items, consumption_env<E>> && ...)
struct checked_items<item_types<Items...>, E> {
  using type =
      rebind_t<item_types, typename unique_types<types<>, Items...>::type>;
};

template <class E> struct sequence_probe {
  using receiver_concept = receiver_tag;
  E get_env() const noexcept { std::terminate(); }
  void set_value() && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
  template <class T> void set_error(T &&) && noexcept { std::terminate(); }
  template <sender I> auto set_next(I &&) { return execution::just(); }
};

template <class F, class List> struct adapted_types {};
template <class F, class... Items>
  requires(std::invocable<F &, Items> && ...)
struct adapted_types<F, item_types<Items...>> {
  using type = item_types<std::invoke_result_t<F &, Items>...>;
};
template <class R, class... Items>
consteval bool accepts_items(item_types<Items...>) {
  return (single_subscriber<Items, R> && ...);
}
} // namespace detail

template <class S, class E = env<>>
  requires sequence_sender<S> && detail::queryable<E>
using item_types_of_t = typename detail::checked_items<
    typename sequence_traits<std::remove_cvref_t<S>, E>::type, E>::type;

template <class S, class F, class E>
struct sequence_traits<detail::mapped_sequence<S, F>, E,
                       std::void_t<item_types_of_t<S, E>>>
    : detail::adapted_types<F, item_types_of_t<S, E>> {};

template <class S, class E = env<>>
concept sequence_sender_in = sequence_sender<S> && requires {
  typename item_types_of_t<S, E>;
  requires std::invocable<subscribe_t, S, detail::sequence_probe<E>>;
};
template <class R, class Items>
concept sequence_receiver_of = detail::sequence_receiver<R> && requires {
  requires detail::accepts_items<R>(Items{});
};
template <class S, class R>
concept sequence_sender_to =
    receiver<R> && sequence_sender_in<S, env_of_t<R>> &&
    sequence_receiver_of<R, item_types_of_t<S, env_of_t<R>>> &&
    std::invocable<subscribe_t, S, R>;

struct get_item_types_t {
  template <class S, class E = env<>>
    requires sequence_sender_in<S, E>
  consteval auto operator()() const noexcept -> item_types_of_t<S, E> {
    return {};
  }
  template <class S, class E = env<>>
    requires sequence_sender_in<S, E>
  constexpr auto operator()(S &&, const E & = {}) const noexcept
      -> item_types_of_t<S, E> {
    return {};
  }
};
inline constexpr get_item_types_t get_item_types{};

template <detail::consumption_owner T> auto empty_sequence() {
  return execution::from_next<T>(
      [] { return execution::just(std::optional<T>{}); });
}

namespace detail {
template <class T> inline constexpr bool is_sequence_vector = false;
template <class T, class A>
inline constexpr bool is_sequence_vector<std::vector<T, A>> = true;
template <class R> struct range_next {
  R range;
  std::optional<std::ranges::iterator_t<R>> cursor;
  auto operator()() & {
    using T = std::ranges::range_value_t<R>;
    if (!cursor)
      cursor.emplace(std::ranges::begin(range));

    std::optional<T> value;
    if (*cursor != std::ranges::end(range)) {
      if constexpr (std::ranges::view<R> && std::ranges::borrowed_range<R>)
        value.emplace(**cursor);
      else if constexpr (std::constructible_from<
                             T, std::ranges::range_reference_t<R>>)
        value.emplace(**cursor);
      else
        value.emplace(std::ranges::iter_move(*cursor));

      ++*cursor;
    }

    return execution::just(std::move(value));
  }
};
} // namespace detail

template <std::ranges::forward_range R>
  requires(!detail::is_sequence_vector<std::remove_cvref_t<R>>) &&
          std::ranges::viewable_range<R> &&
          detail::consumption_owner<std::ranges::range_value_t<R>> &&
          std::same_as<std::remove_cvref_t<std::ranges::range_reference_t<R>>,
                       std::ranges::range_value_t<R>> &&
          (std::constructible_from<std::ranges::range_value_t<R>,
                                   std::ranges::range_reference_t<R>> ||
           (!std::ranges::borrowed_range<R> &&
            std::constructible_from<std::ranges::range_value_t<R>,
                                    std::ranges::range_rvalue_reference_t<R>>))
auto iterate(R &&range) {
  using View = std::views::all_t<R>;

  return execution::from_next<std::ranges::range_value_t<R>>(
      detail::range_next<View>{std::views::all(std::forward<R>(range)), {}});
}

namespace detail {
// Normalize only a chain of synchronous value maps. The upstream grant
// remains a property of the original slot, including under admit_with.
template <class X> struct lower_sequence {};
template <class T, class N> struct lower_sequence<pull_sequence<T, N>> {
  using item = T;
  static auto run(pull_sequence<T, N> s) { return s; }
};
template <class N, class F> struct map_factory {
  N next;
  F map;
  auto operator()() & { return execution::then(std::invoke(next), F(map)); }
};
template <class N, class F> struct pull_access<map_factory<N, F>> {
  using grant = typename pull_access<N>::grant;
  static auto make(map_factory<N, F> &source, grant &slot) {
    return execution::then(pull_access<N>::make(source.next, slot),
                           F(source.map));
  }
};
template <class N, class F> struct first_quota<map_factory<N, F>> {
  static async_semaphore *get(const map_factory<N, F> &s) noexcept {
    return first_quota<N>::get(s.next);
  }
};
template <class N, class F> auto map_next(N n, F f) {
  return map_factory<N, F>{std::move(n), std::move(f)};
}
template <class S, class F>
  requires requires { typename lower_sequence<S>::item; } &&
           std::invocable<F &, typename lower_sequence<S>::item> &&
           consumption_owner<
               std::invoke_result_t<F &, typename lower_sequence<S>::item>>
struct lower_sequence<mapped_sequence<S, value_map<F>>> {
  using input = typename lower_sequence<S>::item;
  using item = std::invoke_result_t<F &, input>;
  struct convert {
    F fn;
    std::optional<item> operator()(std::optional<input> x) {
      if (!x)
        return {};

      return std::optional<item>(std::in_place, std::invoke(fn, std::move(*x)));
    }
  };
  static auto run(mapped_sequence<S, value_map<F>> seq) {
    auto pull = lower_sequence<S>::run(std::move(seq.source));

    return execution::from_next<item>(
        map_next(std::move(pull.next), convert{std::move(seq.function.fn)}));
  }
};
template <class S>
concept lowerable = requires { typename lower_sequence<S>::item; };

// The Flow subscription contract serializes offers through ACK retirement.
// Keep a materialized value alive even when let_value's child is destroyed.
// One ACK gives one credit. Never fake more capacity by queueing items.
template <class R, class P> struct serial_state {
  R receiver;
  P process;
  consumption_report report{};
  std::shared_ptr<void> retained{};
};

// A drain consumes the item itself and keeps the subscriber environment
// intact. Wrapping a report sender in then would change an erased source's
// exact environment and unnecessarily materialize every value.
struct drain_values {};
template <class P, class... Causes>
consteval auto serial_signatures(consumption_errors<Causes...>) {
  if constexpr (std::same_as<P, drain_values>)
    return unique_signatures<set_value_t(), set_stopped_t(),
                             set_error_t(consumption_error<Causes>)...>{};
  else
    return typename consumption_errors<Causes...>::signatures{};
}

template <class R, class P,
          class Errors = consumption_errors<std::exception_ptr>>
struct serial_receiver {
  using receiver_concept = receiver_tag;
  serial_state<R, P> *state;
  decltype(auto) get_env() const noexcept {
    return execution::get_env(state->receiver);
  }
  template <sender S>
    requires std::same_as<P, drain_values>
  auto set_next(S item) {
    return execution::then(std::move(item), [](auto &&...) noexcept {});
  }
  template <sender S>
    requires(!std::same_as<P, drain_values>)
  auto set_next(S item) {
    auto &r = state->report;
    if (r.received == std::numeric_limits<std::size_t>::max())
      throw std::overflow_error("sequence offer count");

    state->retained.reset();
    const auto index = r.received++;
    r.peak_occupied = 1;
    return execution::let_value(std::move(item), [p = state,
                                                  index](auto &...v) {
      using T = std::tuple<std::decay_t<decltype(v)>...>;

      static_assert((consumption_owner<std::decay_t<decltype(v)>> && ...));

      auto owned = std::allocate_shared<T>(consumption_allocator(p->receiver),
                                           std::move(v)...);
      p->retained = owned;
      ++p->report.started;

      return execution::then(std::apply(
                                 [&](auto &...args) {
                                   return std::invoke(p->process, args...,
                                                      std::size_t(index));
                                 },
                                 *owned),
                             [p]() noexcept { ++p->report.completed; });
    });
  }
  void set_value() && noexcept {
    state->retained.reset();
    if constexpr (std::same_as<P, drain_values>)
      execution::set_value(std::move(state->receiver));
    else
      execution::set_value(std::move(state->receiver),
                           std::move(state->report));
  }
  void set_stopped() && noexcept {
    state->retained.reset();
    execution::set_stopped(std::move(state->receiver));
  }
  template <class E> void set_error(E &&e) && noexcept {
    using failure = consumption_error<std::exception_ptr>;

    state->retained.reset();
    if constexpr (std::constructible_from<typename Errors::storage, E>) {
      execution::set_error(std::move(state->receiver), std::forward<E>(e));
    } else if constexpr (consumption_owner<std::decay_t<E>> &&
                         std::is_nothrow_constructible_v<std::decay_t<E>, E> &&
                         std::constructible_from<
                             typename Errors::storage,
                             consumption_error<std::decay_t<E>>>) {
      execution::set_error(
          std::move(state->receiver),
          consumption_error<std::decay_t<E>>{
              consumption_phase::process, std::forward<E>(e), {}});
    } else {
      auto phase = consumption_phase::process;

      std::optional<std::size_t> index;
      if constexpr (requires {
                      phase = e.phase;
                      index = e.index;
                    }) {
        phase = e.phase;
        index = e.index;
      }
      try {
        throw std::forward<E>(e);
      } catch (...) {
        execution::set_error(std::move(state->receiver),
                             failure{phase, std::current_exception(), index});
      }
    }
  }
};
// Producers can declare non-indexed terminal errors separately from
// failures of an item sender or of the downstream ACK.
template <class C, class E, class = void> struct direct_errors {
  using type = types<>;
};
template <class C, class E>
struct direct_errors<
    C, E, std::void_t<typename C::template terminal_signatures_for<E>>> {
  using type = gather_t<set_error_t, std::decay_t,
                        typename C::template terminal_signatures_for<E>>;
};
template <class S, class F, class E>
struct direct_errors<mapped_sequence<S, F>, E> : direct_errors<S, E> {};

template <class S, class E, class = void> struct sequence_errors {
  using type = types<>;
};
template <class T, class N, class E>
struct sequence_errors<pull_sequence<T, N>, E> {
  using type =
      gather_t<set_error_t, std::decay_t,
               completion_signatures_of_t<pull_sender<N>, consumption_env<E>>>;
};
template <class S, class F, class E>
struct sequence_errors<mapped_sequence<S, F>, E> : sequence_errors<S, E> {};

// A merge reports a failing child through the outer indexed operation.
// Preserve that additional level for failures from the downstream ACK too.
template <class S> inline constexpr bool nested_ack = false;
template <class S, class F>
inline constexpr bool nested_ack<mapped_sequence<S, F>> = nested_ack<S>;
template <class... T> using inner_errors = types<consumption_error<T>...>;
template <class S, class List>
using ack_errors =
    std::conditional_t<nested_ack<S>, rebind_t<inner_errors, List>, List>;

template <class S, class E, class List> struct sequence_ack_errors {
  using type = ack_errors<S, List>;
};
template <class S, class F, class E, class List>
struct sequence_ack_errors<mapped_sequence<S, F>, E, List>
    : sequence_ack_errors<S, E, List> {};

template <class S, class P, class E, class Items = item_types_of_t<S, E>>
struct serial_errors;
template <class S, class P, class E, class... I>
struct serial_errors<S, P, E, item_types<I...>> {
  using probe = serial_receiver<sequence_probe<E>, P>;
  using ack_env =
      std::conditional_t<nested_ack<S>, consumption_env<consumption_env<E>>,
                         consumption_env<E>>;
  using type = rebind_t<
      consumption_errors,
      typename concatenate<
          types<std::exception_ptr>, typename direct_errors<S, E>::type,
          typename sequence_errors<S, E>::type,
          typename sequence_ack_errors<
              S, E,
              gather_t<set_error_t, std::decay_t,
                       completion_signatures_of_t<acknowledgement_t<I, probe>,
                                                  ack_env>>>::type...>::type>;
};
template <class S, class P, class E>
using serial_errors_t = typename serial_errors<S, P, E>::type;
template <class S, class P, class R> struct serial_operation {
  using operation_state_concept = operation_state_tag;
  using target = serial_receiver<R, P, serial_errors_t<S, P, env_of_t<R>>>;
  serial_state<R, P> state;
  std::invoke_result_t<subscribe_t, S, target> inner;
  serial_operation(S &&s, P &&p, R &&r)
      : state{std::move(r), std::move(p)},
        inner(execution::subscribe(std::move(s), target{&state})) {}
  serial_operation(serial_operation &&) = delete;
  void start() & noexcept { execution::start(inner); }
};

template <class S, class P> struct serial_consumer {
  using sender_concept = sender_tag;
  S source;
  P process;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    if constexpr ((std::same_as<Self, serial_consumer> ||
                   std::same_as<Self, serial_consumer &&>) &&
                  requires { typename item_types_of_t<S, E>; })
      return serial_signatures<P>(serial_errors_t<S, P, E>{});
    else
      return unavailable_signatures{};
  }
  template <receiver R>
    requires receiver_of<R, decltype(serial_signatures<P>(
                                serial_errors_t<S, P, env_of_t<R>>{}))> &&
             std::invocable<
                 subscribe_t, S,
                 serial_receiver<R, P, serial_errors_t<S, P, env_of_t<R>>>>
  auto connect(R r) && {
    return serial_operation<S, P, R>(std::move(source), std::move(process),
                                     std::move(r));
  }
};
} // namespace detail

template <class S, class F, class Process, class... Options>
  requires detail::lowerable<detail::mapped_sequence<S, F>> &&
           requires(detail::mapped_sequence<S, F> seq, Process p,
                    Options... opts) {
             execution::bounded_consume(
                 detail::lower_sequence<decltype(seq)>::run(std::move(seq)),
                 std::move(p), std::move(opts)...);
           }
auto bounded_consume(detail::mapped_sequence<S, F> seq, Process process,
                     Options... opts) {
  auto pull = detail::lower_sequence<decltype(seq)>::run(std::move(seq));

  return execution::bounded_consume(std::move(pull), std::move(process),
                                    std::move(opts)...);
}

namespace detail {
template <class S> inline constexpr bool adapted_pull = false;
template <class S, class F>
inline constexpr bool adapted_pull<mapped_sequence<S, F>> =
    lowerable<S> || adapted_pull<S>;

// Compose the sender adaptors down to the first actual pull window.
// Each invocation still runs on one input sender and keeps one credit.
template <class S, class F> auto flatten_adaptors(mapped_sequence<S, F> seq) {
  if constexpr (lowerable<S>)
    return seq;
  else {
    auto input = flatten_adaptors(std::move(seq.source));

    return execution::adapt_each(
        std::move(input.source),
        [first = std::move(input.function),
         second = std::move(seq.function)](auto item) mutable {
          return std::invoke(second, std::invoke(first, std::move(item)));
        });
  }
}
} // namespace detail

template <sequence_sender S, class Process>
  requires(!detail::lowerable<S> && !detail::adapted_pull<S>)
auto bounded_consume(S source, Process process, std::size_t bound) {
  detail::validate_consumption(consumption_limits{bound});

  return detail::serial_consumer<S, Process>{std::move(source),
                                             std::move(process)};
}

namespace detail {
struct allocation_query {
  template <class E> auto operator()(const E &e) const noexcept {
    if constexpr (requires { execution::get_allocator(e); })
      return execution::get_allocator(e);
    else
      return std::allocator<std::byte>{};
  }
};
template <class T> struct adapted_slot {
  T input;
  std::shared_ptr<void> output;
};
template <class T, class F, class P> struct adapted_process {
  F adapt;
  P process;
  auto operator()(adapted_slot<T> &slot, std::size_t index) {
    auto item = std::invoke(adapt, execution::just(std::move(slot.input)));

    return execution::let_value(
        execution::read_env(allocation_query{}),
        [this, &slot, index, item = std::move(item)](auto &allocator) mutable {
          return execution::let_value(
              std::move(item),
              [this, &slot, index, &allocator](auto &...values) {
                using tuple = std::tuple<std::decay_t<decltype(values)>...>;

                static_assert(consumption_owner<tuple>);

                auto owned = std::allocate_shared<tuple>(allocator,
                                                         std::move(values)...);
                slot.output = owned;

                return std::apply(
                    [&](auto &...v) {
                      return std::invoke(process, v..., std::size_t(index));
                    },
                    *owned);
              });
        });
  }
};
} // namespace detail

template <class S, class F, class P, class Limit>
  requires detail::adapted_pull<detail::mapped_sequence<S, F>> &&
           (!detail::lowerable<detail::mapped_sequence<S, F>>) &&
           (std::same_as<Limit, consumption_limits> ||
            std::convertible_to<Limit, std::size_t>)
auto bounded_consume(detail::mapped_sequence<S, F> chain, P process,
                     Limit count) {
  auto seq = detail::flatten_adaptors(std::move(chain));

  using base = detail::lower_sequence<decltype(seq.source)>;

  using T = typename base::item;

  using slot = detail::adapted_slot<T>;

  auto source = base::run(std::move(seq.source));
  auto next = detail::map_next(std::move(source.next),
                               [](std::optional<T> x) -> std::optional<slot> {
                                 if (!x)
                                   return {};

                                 return slot{std::move(*x), {}};
                               });

  return execution::bounded_consume<slot>(
      std::move(next),
      detail::adapted_process<T, decltype(seq.function), P>{
          std::move(seq.function), std::move(process)},
      count);
}

template <sequence_sender S> auto ignore_all_values(S source) {
  return detail::serial_consumer<S, detail::drain_values>{std::move(source),
                                                          {}};
}

template <sequence_sender S, class F, class Process, class... Options>
auto bounded_transform(S source, F map, Process process, Options... opts) {
  return execution::bounded_consume(
      execution::transform_each(std::move(source), std::move(map)),
      std::move(process), std::move(opts)...);
}

// Each child has one processing credit. K subscribed children imply at most
// K active process operations. The returned report counts outer sequences.
template <sequence_sender Outer, std::copy_constructible Process>
auto bounded_merge_each(Outer outer, Process process, std::size_t limit) {
  return execution::bounded_consume(
      std::move(outer),
      [process = std::move(process)](auto &inner, std::size_t outer_index) {
        auto consumed = execution::bounded_consume(
            std::move(inner),
            [fn = Process(process),
             outer_index](auto &item, std::size_t inner_index) mutable {
              return std::invoke(fn, item, std::size_t(outer_index),
                                 inner_index);
            },
            1u);

        return execution::then(std::move(consumed),
                               [](consumption_report) noexcept {});
      },
      limit);
}

template <sequence_sender S, class Process>
auto bounded_merge(std::vector<S> sources, Process process, std::size_t limit) {
  return execution::bounded_merge_each(execution::iterate(std::move(sources)),
                                       std::move(process), limit);
}

// A terminal prefetch buffer. The oldest slot is delivered asynchronously
// while later reads can fill the remaining slots. No independent queue.
template <sequence_sender S, class Deliver>
  requires detail::lowerable<S>
auto buffer(S source, Deliver deliver, std::size_t capacity) {
  return execution::bounded_consume(
      std::move(source), [](auto &, std::size_t) { return execution::just(); },
      consumption_limits{capacity}, detail::fixed_reservation{},
      execution::async_commit(std::move(deliver)));
}

// A single, input-ordered reducer after parallel in-place preparation.
// The accumulator belongs to the caller and must survive the operation.
template <sequence_sender S, class Process, class Acc, class Reduce>
  requires detail::lowerable<S>
auto bounded_reduce(S source, Process prepare, Acc &acc, Reduce reduce,
                    std::size_t limit) {
  return execution::bounded_consume(
      std::move(source), std::move(prepare), consumption_limits{limit},
      detail::fixed_reservation{},
      [ptr = std::addressof(acc),
       fn = std::move(reduce)](auto &item, std::size_t i) mutable noexcept {
        static_assert(std::is_nothrow_invocable_v<Reduce &, Acc &,
                                                  decltype(item), std::size_t>);

        std::invoke(fn, *ptr, item, std::size_t(i));
      });
}

} // namespace flow::execution

namespace flow::execution {
struct merge_limits {
  std::size_t max_sources;
  std::size_t max_inflight;
  std::size_t max_bytes = std::numeric_limits<std::size_t>::max();
  std::size_t reserve_per_pull = 0;
};
namespace detail {
template <class T, class N>
auto share_window(pull_sequence<T, N> s, async_semaphore &quota) {
  // This semaphore is private to the merge. Every child acquires it
  // before its public permits, independently of allocation addresses.
  return execution::from_next<T>(
      shared_admission<N>{&quota, std::move(s.next), true});
}
template <class Process> struct merge_process {
  std::shared_ptr<async_semaphore> quota;
  Process process;
  template <lowerable S> auto operator()(S &source, std::size_t outer) {
    auto child =
        share_window(lower_sequence<S>::run(std::move(source)), *quota);
    auto s = execution::bounded_consume(
        std::move(child),
        [fn = Process(process), outer](auto &value, std::size_t index) mutable {
          return std::invoke(fn, value, std::size_t(outer), std::size_t(index));
        },
        1u);

    return execution::then(std::move(s), [](consumption_report) noexcept {});
  }
};
} // namespace detail
template <sequence_sender Outer, std::copy_constructible Process>
auto bounded_merge_each(Outer outer, Process process, merge_limits limits) {
  detail::validate_consumption(consumption_limits{limits.max_sources});

  detail::validate_consumption(consumption_limits{
      limits.max_inflight, limits.max_bytes, limits.reserve_per_pull});

  auto count = limits.max_inflight;
  if (limits.reserve_per_pull)
    count = std::min(count, limits.max_bytes / limits.reserve_per_pull);

  return execution::bounded_consume(
      std::move(outer),
      detail::merge_process<Process>{std::make_shared<async_semaphore>(count),
                                     std::move(process)},
      limits.max_sources);
}
template <sequence_sender S, class Process>
auto bounded_merge(std::vector<S> sources, Process process,
                   merge_limits limits) {
  return execution::bounded_merge_each(execution::iterate(std::move(sources)),
                                       std::move(process), limits);
}

namespace detail {
template <class Outer> struct merged_source {
  using sequence_sender_concept = sequence_sender_tag;
  using child = typename lower_sequence<Outer>::item;
  using value = typename lower_sequence<child>::item;
  template <class>
  using item_types_for =
      item_types<decltype(execution::just(std::declval<value>()))>;
  Outer source;
  std::size_t active;

  template <class R> struct offer {
    R *target;
    auto operator()(value &item, std::size_t, std::size_t) {
      return execution::set_next(*target, execution::just(std::move(item)));
    }
  };
  template <class R> struct operation {
    using operation_state_concept = operation_state_tag;
    R target;
    using work = decltype(execution::bounded_merge_each(
        std::declval<Outer>(), offer<R>{}, merge_limits{1, 1}));
    connect_result_t<work, sequence_terminal<R>> inner;
    operation(Outer &&s, std::size_t k, R &&r)
        : target(std::move(r)),
          inner(execution::connect(
              execution::bounded_merge_each(std::move(s), offer<R>{&target},
                                            merge_limits{k, 1}),
              sequence_terminal<R>{&target})) {}
    operation(operation &&) = delete;
    void start() & noexcept { execution::start(inner); }
  };
  template <sequence_receiver R>
    requires std::invocable<set_next_t, R &,
                            decltype(execution::just(std::declval<value>()))>
  auto subscribe(R r) && {
    return operation<R>(std::move(source), active, std::move(r));
  }
};
template <class Outer>
inline constexpr bool nested_ack<merged_source<Outer>> = true;
template <class Outer, class E>
struct sequence_errors<merged_source<Outer>, E> {
  using inner = typename lower_sequence<Outer>::item;
  using causes = typename sequence_errors<inner, consumption_env<E>>::type;
  using type =
      typename concatenate<typename sequence_errors<Outer, E>::type,
                           types<consumption_error<std::exception_ptr>>,
                           rebind_t<inner_errors, causes>>::type;
};
} // namespace detail
template <detail::lowerable Outer>
  requires detail::lowerable<typename detail::lower_sequence<Outer>::item>
auto merge_each(Outer source, std::size_t active = 1) {
  detail::validate_consumption(consumption_limits{active});
  return detail::merged_source<Outer>{std::move(source), active};
}
template <detail::lowerable S>
auto merge(std::vector<S> children, std::size_t active = 1) {
  return execution::merge_each(execution::iterate(std::move(children)), active);
}
} // namespace flow::execution
