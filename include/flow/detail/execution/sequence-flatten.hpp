#pragma once

#include <flow/detail/execution/sequence-algorithms.hpp>
#include <flow/detail/execution/sequence-erasure.hpp>

namespace flow::execution::detail {
// The success of an outer item carries one owning sequence. Unary is
// required here, not for the leaf senders, which may have arbitrary arity.
template <class Child>
  requires sequence_sender<std::decay_t<Child>> &&
               std::constructible_from<std::decay_t<Child>, Child>
using child_type = std::decay_t<Child>;

template <class E, class I>
using offered_signatures = completion_signatures_of_t<I, consumption_env<E>>;
template <class E, class Items> struct outer_items {};
template <class E, class... I>
  requires(requires {
    typename gather_t<set_value_t, child_type, offered_signatures<E, I>>;
  } && ...)
struct outer_items<E, item_types<I...>> {
  using children = typename concatenate<
      gather_t<set_value_t, child_type, offered_signatures<E, I>>...>::type;
  using errors = typename concatenate<
      gather_t<set_error_t, std::decay_t, offered_signatures<E, I>>...>::type;
};
// The child's subscription sees the parent's cancellation and retirement.
// An exact-environment source may only accept the original environment.
template <class C, class E>
using child_env = std::conditional_t<requires {
  typename item_types_of_t<C, consumption_env<E>>;
}, consumption_env<E>, E>;
template <class C, class E>
using child_items = item_types_of_t<C, child_env<C, E>>;

template <class C, class E>
using child_direct_errors = typename direct_errors<C, child_env<C, E>>::type;

template <class E, class Children> struct leaf_items {};
template <class E, class... C>
  requires(sequence_sender_in<C, child_env<C, E>> && ...)
struct leaf_items<E, types<C...>> {
  using type = rebind_t<
      item_types,
      typename concatenate<rebind_t<types, child_items<C, E>>...>::type>;
  using errors = typename concatenate<
      typename sequence_errors<C, child_env<C, E>>::type...>::type;
  using direct = typename concatenate<child_direct_errors<C, E>...>::type;
  template <class List>
  using ack = typename concatenate<
      typename sequence_ack_errors<C, child_env<C, E>, List>::type...>::type;
};
template <class S, class E>
using outer_info = outer_items<E, item_types_of_t<S, E>>;
template <class S, class E>
using leaves = leaf_items<E, typename outer_info<S, E>::children>;

template <class R>
struct merge_state : std::enable_shared_from_this<merge_state<R>> {
  R target;
  std::size_t active;
  bool mapper;
  async_semaphore children;
  async_semaphore offers{1};
  inplace_stop_source stop;
  merge_state(R &&r, std::size_t k, bool mapped)
      : target(std::move(r)), active(k), mapper(mapped), children(k) {}
};

// Both queues use async_semaphore's non-recursive, unlocked grant dispatch.
// Only a started ACK enters a queue. The offer itself stays in that ACK.
template <class I, class R, class A, bool Outer> struct flatten_operation;

template <class C, class R, class... I>
consteval auto child_failures(item_types<I...>) {
  using E = env_of_t<R>;

  using Env = child_env<C, E>;

  using causes = typename concatenate<
      types<std::exception_ptr>, typename sequence_errors<C, Env>::type,
      typename sequence_ack_errors<
          C, Env,
          gather_t<set_error_t, std::decay_t,
                   offered_signatures<E, acknowledgement_t<I, R>>>>::type...>::
      type;

  return typename concatenate<child_direct_errors<C, E>,
                              rebind_t<inner_errors, causes>>::type{};
}
template <class R, class... C> consteval auto all_failures(types<C...>) {
  return typename concatenate<decltype(child_failures<C, R>(
      child_items<C, env_of_t<R>>{}))...>::type{};
}

template <class I, class R, bool Outer> consteval auto flatten_failures() {
  using E = env_of_t<R>;
  if constexpr (Outer) {
    using info = outer_items<E, item_types<I>>;

    return
        typename concatenate<types<std::exception_ptr>, typename info::errors,
                             decltype(all_failures<R>(
                                 typename info::children{}))>::type{};
  } else {
    return typename concatenate<
        types<std::exception_ptr>,
        gather_t<set_error_t, std::decay_t,
                 offered_signatures<E, acknowledgement_t<I, R>>>>::type{};
  }
}
template <class... T>
using ack_signatures =
    unique_signatures<set_value_t(), set_stopped_t(), set_error_t(T)...>;

template <class I, class R, bool Outer> struct flatten_ack;
template <class Item, class R, class A, bool Outer, class C = void>
struct flatten_destination {
  using Op = flatten_operation<Item, R, A, Outer>;
  using receiver_concept = receiver_tag;
  Op *op;
  using E = env_of_t<R>;
  using Env = std::conditional_t<std::is_void_v<C>, consumption_env<E>,
                                 child_env<C, E>>;
  Env get_env() const noexcept {
    if constexpr (std::same_as<Env, E>)
      return execution::get_env(op->work.state->target);
    else
      return op->environment();
  }
  template <sender I>
    requires(!std::is_void_v<C>) && std::invocable<set_next_t, R &, I>
  auto set_next(I item) {
    return flatten_ack<I, R, false>{op->work.state, std::move(item)};
  }
  template <class... V> void set_value(V &&...v) && noexcept {
    if constexpr (std::is_void_v<C> && Outer)
      op->launch(std::forward<V>(v)...);
    else
      op->finish(false);
  }
  void set_stopped() && noexcept { op->finish(true); }
  template <class T> void set_error(T &&error) && noexcept {
    op->fail(std::forward<T>(error));
  }
};
template <class I, class R, bool Outer> struct flatten_ack {
  using sender_concept = sender_tag;
  using errors =
      typename unique_list<decltype(flatten_failures<I, R, Outer>())>::type;
  using completion_signatures = rebind_t<ack_signatures, errors>;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return completion_signatures{};
  }
  std::shared_ptr<merge_state<R>> state;
  I item;
  template <class A, class... C>
  static consteval bool subscribable(types<C...>) {
    return (std::invocable<subscribe_t, C,
                           flatten_destination<I, R, A, Outer, C>> &&
            ...);
  }
  template <receiver A>
    requires receiver_of<A, completion_signatures> &&
             ((Outer && sender_to<I, flatten_destination<I, R, A, Outer>> &&
               subscribable<A>(typename outer_items<
                               env_of_t<R>, item_types<I>>::children{})) ||
              (!Outer && sender_to<acknowledgement_t<I, R>,
                                   flatten_destination<I, R, A, Outer>>))
  auto connect(A ack) && {
    return flatten_operation<I, R, A, Outer>(std::move(*this), std::move(ack));
  }
};

template <class I, class R, class A, bool Outer> struct flatten_operation {
  using operation_state_concept = operation_state_tag;
  using work_type = flatten_ack<I, R, Outer>;
  using E = env_of_t<R>;
  using destination = flatten_destination<I, R, A, Outer>;
  work_type work;
  A ack;
  std::optional<consumption_registration<env_of_t<A>>> registration;
  async_semaphore::permit credit;
  struct grant {
    using receiver_concept = receiver_tag;
    flatten_operation *op;
    bool demand{};
    prop<get_stop_token_t, inplace_stop_token> get_env() const noexcept {
      return {get_stop_token, op->work.state->stop.get_token()};
    }
    void set_value(async_semaphore::permit p) && noexcept {
      if (demand) {
        p.reset();
        op->run();
      } else {
        op->admit(std::move(p));
      }
    }
    void set_stopped() && noexcept { op->finish(true); }
  };
  acquire_operation<grant> acquire;
  std::optional<acquire_operation<grant>> demand;
  native::detail::child_retirement holds{
      this,
      [](void *p) noexcept { static_cast<flatten_operation *>(p)->publish(); }};
  std::optional<rebind_t<variant_or_empty, typename work_type::errors>> failure;
  bool stopped{};
  erased_subscription input, child;

  flatten_operation(work_type &&w, A &&a)
      : work(std::move(w)), ack(std::move(a)),
        acquire(execution::connect(
            execution::async_acquire(Outer ? work.state->children
                                           : work.state->offers),
            grant{this})) {}
  flatten_operation(flatten_operation &&) = delete;

  consumption_env<E> environment() noexcept {
    return {work.state->stop.get_token(),
            holds,
            {execution::get_env(work.state->target)},
            held_permit(execution::get_env(ack))};
  }
  void start() & noexcept {
    registration.emplace(
        execution::get_stop_token(execution::get_env(ack)),
        consumption_cancel{
            work.state.get(), [](void *p) noexcept {
              auto keep =
                  static_cast<merge_state<R> *>(p)->weak_from_this().lock();
              keep->stop.request_stop();
            }});
    execution::start(acquire);
  }
  void admit(async_semaphore::permit p) noexcept {
    credit = std::move(p);
    if constexpr (Outer) {
      // Respect an outstanding downstream ACK before invoking another
      // factory. Asynchronous children can still fill all child credits.
      if (work.state->mapper) {
        demand.emplace(emplace_operation{[&] {
          return execution::connect(
              execution::async_acquire(work.state->offers), grant{this, true});
        }});
        execution::start(*demand);

        return;
      }
    }

    run();
  }
  void run() noexcept {
    if (work.state->stop.stop_requested())
      return finish(true);
    try {
      input = keep_subscription(ack, [&] {
        if constexpr (Outer)
          return execution::connect(std::move(work.item), destination{this});
        else
          return execution::connect(
              execution::set_next(work.state->target, std::move(work.item)),
              destination{this});
      });
    } catch (...) {
      return fail(std::current_exception());
    }

    holds.retain();
    execution::start(input);
    holds.release();
  }
  template <class C> void launch(C &&source) noexcept {
    if (work.state->stop.stop_requested())
      return finish(true);
    try {
      child = keep_subscription(ack, [&] {
        return execution::subscribe(
            std::decay_t<C>(std::forward<C>(source)),
            flatten_destination<I, R, A, Outer, std::decay_t<C>>{this});
      });
    } catch (...) {
      return fail(std::current_exception());
    }

    holds.retain();
    execution::start(child);
    holds.release();
  }
  template <class T> void fail(T &&error) noexcept {
    // A borrowed error can throw on copy even when its owned type has
    // a nonthrowing move. Never let that escape the completion callback.
    try {
      if constexpr (consumption_owner<std::decay_t<T>> &&
                    std::constructible_from<
                        typename decltype(failure)::value_type, T>)
        failure.emplace(std::forward<T>(error));
      else
        throw std::forward<T>(error);
    } catch (...) {
      failure.emplace(std::current_exception());
    }

    finish(true);
  }
  void finish(bool cancel) noexcept {
    stopped = cancel;
    if (cancel)
      work.state->stop.request_stop();

    child.owner.reset();
    input.owner.reset();
    holds.release();
  }
  void publish() noexcept {
    registration.reset();
    credit.reset();
    if (failure)
      std::visit(
          [this](auto &e) noexcept {
            execution::set_error(std::move(ack), std::move(e));
          },
          *failure);
    else if (stopped)
      execution::set_stopped(std::move(ack));
    else
      execution::set_value(std::move(ack));
  }
};

template <class R> struct flatten_receiver {
  using receiver_concept = receiver_tag;
  std::shared_ptr<merge_state<R>> state;
  decltype(auto) get_env() const noexcept {
    return execution::get_env(state->target);
  }
  template <sender I> auto set_next(I item) {
    return flatten_ack<I, R, true>{state, std::move(item)};
  }
  void set_value() && noexcept {
    execution::set_value(std::move(state->target));
  }
  void set_stopped() && noexcept {
    execution::set_stopped(std::move(state->target));
  }
  template <class T>
    requires std::invocable<set_error_t, R, T>
  void set_error(T &&e) && noexcept {
    execution::set_error(std::move(state->target), std::forward<T>(e));
  }
};

template <class S> struct subscribed_merge {
  using sequence_sender_concept = sequence_sender_tag;
  template <class E> using item_types_for = typename leaves<S, E>::type;
  S source;
  std::size_t active;
  bool mapper{};
  template <sequence_receiver R>
    requires sequence_receiver_of<R, item_types_for<env_of_t<R>>> &&
             std::invocable<subscribe_t, S, flatten_receiver<R>>
  auto subscribe(R r) && {
    auto state = std::allocate_shared<merge_state<R>>(
        consumption_allocator(r), std::move(r), active, mapper);

    return execution::subscribe(std::move(source),
                                flatten_receiver<R>{std::move(state)});
  }
};
template <class S, class E, class List>
struct sequence_ack_errors<subscribed_merge<S>, E, List> {
  using type = typename sequence_ack_errors<
      S, E,
      rebind_t<inner_errors, typename leaves<S, E>::template ack<List>>>::type;
};
template <class S, class E>
struct direct_errors<subscribed_merge<S>, E> : direct_errors<S, E> {};
template <class S, class E> struct sequence_errors<subscribed_merge<S>, E> {
  using type = typename concatenate<
      typename sequence_errors<S, E>::type,
      typename sequence_ack_errors<
          S, E,
          typename concatenate<
              typename outer_info<S, E>::errors, typename leaves<S, E>::direct,
              types<consumption_error<std::exception_ptr>>,
              rebind_t<inner_errors, typename leaves<S, E>::errors>>::type>::
          type>::type;
};

template <class S>
concept pull_merge =
    lowerable<S> && lowerable<typename lower_sequence<S>::item>;

template <class F> struct make_child {
  std::shared_ptr<F> fn;
  template <sender I> auto operator()(I item) {
    return execution::then(
        std::move(item),
        [owner = fn]<class... T>(T &&...v) -> std::invoke_result_t<F &, T...> {
          return std::invoke(*owner, std::forward<T>(v)...);
        });
  }
};

template <class R> struct pull_credits<flatten_receiver<R>> {
  static std::size_t count(const flatten_receiver<R> &r) noexcept {
    return r.state->active;
  }
};
template <class R, class F>
struct pull_credits<mapped_receiver<flatten_receiver<R>, make_child<F>>> {
  static std::size_t
  count(const mapped_receiver<flatten_receiver<R>, make_child<F>> &r) noexcept {
    return r.destination.state->active;
  }
};
} // namespace flow::execution::detail

namespace flow::execution {
// A serial producer grants only one concurrent offer. 'active' is a
// ceiling, never authority to return early or detach the inner work.
template <sequence_sender S>
  requires(!detail::pull_merge<S>)
auto merge_each(S source, std::size_t active = 1) {
  detail::validate_consumption(consumption_limits{active});
  return detail::subscribed_merge<S>{std::move(source), active};
}
template <sequence_sender C>
  requires(!detail::lowerable<C>) && detail::consumption_owner<C>
auto merge(std::vector<C> children, std::size_t active = 1) {
  return execution::merge_each(execution::iterate(std::move(children)), active);
}
inline auto merge_each(std::size_t active = 1) {
  return detail::sequence_closure{
      [active](auto s) { return execution::merge_each(std::move(s), active); }};
}
template <sequence_sender S, class F>
  requires std::is_nothrow_move_constructible_v<F>
auto flat_map(S s, F f, std::size_t active = 1) {
  detail::validate_consumption(consumption_limits{active});

  auto mapped = execution::adapt_each(
      std::move(s), detail::make_child<F>{std::make_shared<F>(std::move(f))});

  return detail::subscribed_merge<decltype(mapped)>{std::move(mapped), active,
                                                    true};
}
template <class F>
  requires(!sequence_sender<F>) && std::is_nothrow_move_constructible_v<F>
auto flat_map(F f, std::size_t active = 1) {
  return detail::sequence_closure{[f = std::move(f), active](auto s) mutable {
    return execution::flat_map(std::move(s), std::move(f), active);
  }};
}
} // namespace flow::execution
