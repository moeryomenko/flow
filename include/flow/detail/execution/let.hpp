#pragma once

#include <flow/detail/execution/variants.hpp>

#include <concepts>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution {

namespace detail {

template <class Scheduler> struct start_environment {
  Scheduler scheduler;

  constexpr Scheduler query(get_start_scheduler_t) const noexcept {
    return scheduler;
  }

  constexpr decltype(auto) query(get_domain_t tag) const
      noexcept(noexcept(scheduler.query(tag)))
    requires requires { scheduler.query(tag); }
  {
    return scheduler.query(tag);
  }
};

template <class Channel, class S, class E>
constexpr auto let_env(const S &source, const E &environment) noexcept {
  const auto forwarded = forwarded_environment<const E &>{environment};
  if constexpr (requires {
                  get_completion_scheduler<Channel>(get_env(source), forwarded);
                }) {
    return start_environment{
        get_completion_scheduler<Channel>(get_env(source), forwarded)};
  } else if constexpr (requires {
                         get_completion_domain<Channel>(get_env(source),
                                                        forwarded);
                       }) {
    return prop{get_domain,
                get_completion_domain<Channel>(get_env(source), forwarded)};
  } else {
    return env<>{};
  }
}

// A known collision must not advertise the caller's start scheduler.
// Keep get_scheduler, domain, allocator, stop token and forwarding queries.
template <class Base> struct conflicted_overlay : Base {};

template <class E> struct without_start_scheduler {
  E environment;
  template <forwarding_query_type Q, class... A>
    requires(!std::same_as<Q, get_start_scheduler_t>) && has_query<E, Q, A...>
  constexpr decltype(auto) query(const Q &q, A &&...args) const noexcept(
      noexcept(std::as_const(environment).query(q, std::forward<A>(args)...))) {
    return std::as_const(environment).query(q, std::forward<A>(args)...);
  }
};

template <class Overlay, class E> struct let_parent {
  using type = forwarded_environment<E>;
};
template <class Base, class E> struct let_parent<conflicted_overlay<Base>, E> {
  using type = without_start_scheduler<E>;
};
template <class Overlay, class E>
using let_parent_t = typename let_parent<Overlay, E>::type;

// Use the same key for discovery, noexcept analysis and completion.
// All arguments already have to be captured by decay for let_*.
template <class Channel, class S, class E> struct let_routing {
  using Source = std::remove_reference_t<S>;
  using Parent = std::remove_reference_t<E>;
  using Forward = forwarded_environment<const Parent &>;
  struct common {};
  struct conflict {};

  template <class... A> static consteval auto choose() {
    using Sig = Channel(std::decay_t<A>...);

    using Exact = signature_scheduler_t<Sig>;
    if constexpr (requires(const Source &s, const Forward &e) {
                    get_completion_scheduler<Channel>(get_env(s), e);
                  }) {
      return common{};
    } else if constexpr (requires(const Source &s, const Forward &e) {
                           {
                             try_query(get_env(s), Exact{}, e)
                           } noexcept -> snapshot_scheduler;
                         }) {
      return Exact{};
    } else if constexpr (conflicting_route<env_of_t<Source>, Sig, Forward>) {
      return conflict{};
    } else {
      return common{};
    }
  }
  template <class... A> using key = decltype(choose<A...>());

  template <class K>
  static constexpr auto read(const Source &s, const Parent &e) noexcept {
    if constexpr (std::same_as<K, common>) {
      return let_env<Channel>(s, e);
    } else if constexpr (std::same_as<K, conflict>) {
      using Base = decltype(let_env<Channel>(s, e));
      return conflicted_overlay<Base>{let_env<Channel>(s, e)};
    } else {
      const auto forwarded = Forward{e};
      // Signature attributes supply a resolved scheduler. Copy the
      // value before the predecessor or its attributes can be destroyed.
      return start_environment{try_query(get_env(s), K{}, forwarded)};
    }
  }
  template <class K>
  using overlay = decltype(read<K>(std::declval<const Source &>(),
                                   std::declval<const Parent &>()));

  // Snapshot before predecessor connect moves the source. Store each
  // distinct key once, even when two signatures have the same decay.
  template <class K> struct slot {
    [[no_unique_address]] overlay<K> value;
  };
  template <class... Keys> struct table : slot<Keys>... {
    constexpr table(const Source &s, const Parent &e) noexcept
        : slot<Keys>{read<Keys>(s, e)}... {}
    template <class... A> constexpr const auto &select() const noexcept {
      return static_cast<const slot<key<A...>> &>(*this).value;
    }
  };

  template <class Sigs>
  using storage =
      rebind_t<table, typename unique_list<gather_t<Channel, key, Sigs>>::type>;
};

template <class Channel, class S, class E, class... A>
using let_overlay = typename let_routing<Channel, S, E>::template overlay<
    typename let_routing<Channel, S, E>::template key<A...>>;

template <class E> struct signature_receiver {
  using receiver_concept = receiver_tag;

  [[noreturn]] E get_env() const noexcept { std::terminate(); }
  template <class... A> void set_value(A &&...) && noexcept {
    std::terminate();
  }
  template <class Error> void set_error(Error &&) && noexcept {
    std::terminate();
  }
  void set_stopped() && noexcept { std::terminate(); }
};

template <class Env, class Nested> consteval bool throws_nested_connect() {
  if constexpr (sender_to<Nested, signature_receiver<Env>>) {
    return !noexcept(
        execution::connect(std::declval<Nested>(), signature_receiver<Env>{}));
  } else {
    return true;
  }
}

template <class Selected, class Fn, class Child, class... E>
struct let_signature {
  template <class Tag, class... A>
  static consteval auto for_channel(Tag (*)(A...)) {
    if constexpr (!std::same_as<Selected, Tag>) {
      return completion_signatures<Tag(A...)>{};
    } else if constexpr (valid_channel(static_cast<Tag (*)(A...)>(nullptr))) {
      using Nested = std::invoke_result_t<Fn, std::decay_t<A> &...>;

      return map_signatures(
          [](auto nested) { return add_exception<Nested, A...>(nested); },
          discover_signatures<Nested, nested_environment<E, A...>...>());
    } else {
      return unavailable_signatures{};
    }
  }

  template <class... Sigs>
  static consteval auto make(completion_signatures<Sigs...>) {
#if defined(FLOW_EXECUTION_CXX26_PACKS)
    // Check the independently decidable let requirements for all alternatives
    // before querying possibly environment-dependent nested senders.
    if constexpr ((valid_channel(static_cast<Sigs *>(nullptr)) && ...)) {
      return map_signature_queries(
          [](auto... sets) { return merge_signatures<decltype(sets)...>{}; },
          []<class = void>() {
            return for_channel(static_cast<Sigs *>(nullptr));
          }...);
    } else {
      return unavailable_signatures{};
    }
#else
    return map_signatures(
        [](auto... sets) { return merge_signatures<decltype(sets)...>{}; },
        for_channel(static_cast<Sigs *>(nullptr))...);
#endif
  }

private:
  template <class Tag, class... A>
  static consteval bool valid_channel(Tag (*)(A...)) {
    if constexpr (!std::same_as<Selected, Tag>) {
      return true;
    } else if constexpr (decay_capture_possible<A...> &&
                         std::invocable<Fn, std::decay_t<A> &...>) {
      return sender<std::invoke_result_t<Fn, std::decay_t<A> &...>>;
    } else {
      return false;
    }
  }

  template <class Parent, class... A>
  using nested_environment =
      env<const let_overlay<Selected, Child, Parent, A...> &,
          let_parent_t<let_overlay<Selected, Child, Parent, A...>, Parent>>;

  template <class Nested, class... A>
  static constexpr bool may_throw =
      sizeof...(E) == 0 ||
      !(std::is_nothrow_constructible_v<std::decay_t<A>, A> && ...) ||
      !std::is_nothrow_invocable_v<Fn, std::decay_t<A> &...> ||
      (throws_nested_connect<nested_environment<E, A...>, Nested>() || ...);

  template <class Nested, class... A, class... Result>
  static consteval auto add_exception(completion_signatures<Result...>) {
    return merge_signatures<
        completion_signatures<Result...>,
        std::conditional_t<may_throw<Nested, A...>, exception_signature,
                           completion_signatures<>>>{};
  }

public:
  // A failure before start and an exception delivered by the replacement
  // are distinct sites even when they share one predecessor signature.
  template <class Tag, class... A>
  static consteval bool exception_collision(Tag (*)(A...)) {
    if constexpr (std::same_as<Tag, Selected>) {
      using Nested = std::invoke_result_t<Fn, std::decay_t<A> &...>;

      using Result =
          completion_signatures_of_t<Nested, nested_environment<E, A...>...>;

      return may_throw<Nested, A...> &&
             (terminal_paths<unknown_site, Result>::template contains_signature<
                  set_error_t(std::exception_ptr)> ||
              (std::same_as<
                   typename let_routing<Selected, Child, E>::template key<A...>,
                   typename let_routing<Selected, Child, E>::conflict> ||
               ...));
    } else {
      return false;
    }
  }
};

template <class R, class Overlay> struct nested_let_receiver {
  using receiver_concept = receiver_tag;

  R *receiver;
  const Overlay *overlay;

  constexpr auto get_env() const noexcept {
    using Parent = let_parent_t<Overlay, env_of_t<R>>;

    return env<const Overlay &, Parent>{*overlay,
                                        Parent{execution::get_env(*receiver)}};
  }

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    execution::set_value(std::move(*receiver), std::forward<A>(args)...);
  }

  template <class E> constexpr void set_error(E &&error) && noexcept {
    execution::set_error(std::move(*receiver), std::forward<E>(error));
  }

  constexpr void set_stopped() && noexcept {
    execution::set_stopped(std::move(*receiver));
  }
};

template <class State, class E> struct predecessor_receiver {
  using receiver_concept = receiver_tag;

  State *state;

  constexpr forwarded_environment<E> get_env() const noexcept {
    return {execution::get_env(state->receiver())};
  }

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    state->complete(execution::set_value, std::forward<A>(args)...);
  }

  template <class Error> constexpr void set_error(Error &&error) && noexcept {
    state->complete(execution::set_error, std::forward<Error>(error));
  }

  constexpr void set_stopped() && noexcept {
    state->complete(execution::set_stopped);
  }
};

template <class R> struct let_receiver_storage {
  [[no_unique_address]] R value;

  template <class Receiver>
  constexpr explicit let_receiver_storage(Receiver &&receiver) noexcept(
      std::is_nothrow_constructible_v<R, Receiver>)
      : value(std::forward<Receiver>(receiver)) {}
};

template <class State, class R, class E> struct let_predecessor_receiver {
  using receiver_concept = receiver_tag;

  let_receiver_storage<R> *state;

  constexpr forwarded_environment<E> get_env() const noexcept {
    return {execution::get_env(state->value)};
  }

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    static_cast<State *>(state)->complete(execution::set_value,
                                          std::forward<A>(args)...);
  }

  template <class Error> constexpr void set_error(Error &&error) && noexcept {
    static_cast<State *>(state)->complete(execution::set_error,
                                          std::forward<Error>(error));
  }

  constexpr void set_stopped() && noexcept {
    static_cast<State *>(state)->complete(execution::set_stopped);
  }
};

template <class Factory> struct emplace_operation {
  [[no_unique_address]] Factory factory;

  constexpr operator std::invoke_result_t<Factory>() && noexcept(
      std::is_nothrow_invocable_v<Factory>) {
    return std::invoke(std::move(factory));
  }
};

template <class Selected, class Fn, class R, class Child>
class let_operation : private let_receiver_storage<R> {
  template <class, class, class> friend struct let_predecessor_receiver;

public:
  constexpr const R &receiver() const noexcept { return this->value; }

private:
  using E = env_of_t<R>;
  using Routing = let_routing<Selected, Child, E>;
  using Predecessor = let_predecessor_receiver<let_operation, R, E>;
  using PredecessorOp = connect_result_t<Child, Predecessor>;
  template <class... A>
  using nested_receiver =
      nested_let_receiver<R, let_overlay<Selected, Child, E, A...>>;
  using SourceSigs =
      completion_signatures_of_t<Child, forwarded_environment<E>>;

  template <class... A>
  using nested_operation =
      connect_result_t<std::invoke_result_t<Fn, std::decay_t<A> &...>,
                       nested_receiver<A...>>;

  template <class... Types>
  using arguments_variant = variant_or_empty<std::monostate, Types...>;

  template <class... Ops>
  using operation_variant =
      variant_or_empty<std::monostate, PredecessorOp, Ops...>;

  using Arguments = rebind_t<arguments_variant,
                             gather_t<Selected, decayed_tuple, SourceSigs>>;
  using Operations = rebind_t<operation_variant,
                              gather_t<Selected, nested_operation, SourceSigs>>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver, class F>
  constexpr let_operation(Receiver &&receiver, F &&fn, Child &&source) noexcept(
      std::is_nothrow_constructible_v<R, Receiver> &&
      noexcept(Fn(receiver_capture(std::forward<F>(fn),
                                   std::declval<const R &>()))) &&
      noexcept(execution::connect(std::forward<Child>(source),
                                  Predecessor{nullptr})))
      : let_receiver_storage<R>(std::forward<Receiver>(receiver)),
        fn_(receiver_capture(std::forward<F>(fn), this->value)),
        routes_(source, get_env(this->value)),
        operations_(std::in_place_type<PredecessorOp>,
                    emplace_operation{
                        [&]() noexcept(noexcept(execution::connect(
                            std::forward<Child>(source), Predecessor{this}))) {
                          return execution::connect(std::forward<Child>(source),
                                                    Predecessor{this});
                        }}) {}

  let_operation(let_operation &&) = delete;

  constexpr void start() & noexcept {
    execution::start(std::get<PredecessorOp>(operations_));
  }

  template <class Channel, class... A>
  constexpr void complete(Channel signal, A &&...args) noexcept {
    if constexpr (std::same_as<Channel, Selected>) {
      using Args = decayed_tuple<A...>;

      using Operation = nested_operation<A...>;

      using Nested = nested_receiver<A...>;

      using Next = std::invoke_result_t<Fn, std::decay_t<A> &...>;

      Operation *operation;
      try {
        auto &values =
            arguments_.template emplace<Args>(std::forward<A>(args)...);
        operations_.template emplace<std::monostate>();
        auto &&next = std::apply(std::move(fn_), values);
        operation = std::addressof(
            operations_.template emplace<Operation>(emplace_operation{
                [&]() noexcept(noexcept(execution::connect(
                    std::forward<Next>(next), Nested{nullptr, nullptr}))) {
                  return execution::connect(
                      std::forward<Next>(next),
                      Nested{&this->value, &routes_.template select<A...>()});
                }}));
      } catch (...) {
        if constexpr (!std::is_nothrow_constructible_v<Args, A...> ||
                      !std::is_nothrow_invocable_v<Fn, std::decay_t<A> &...> ||
                      !noexcept(execution::connect(std::declval<Next>(),
                                                   Nested{nullptr, nullptr}))) {
          execution::set_error(std::move(this->value),
                               std::current_exception());

          return;
        } else {
          std::terminate();
        }
      }

      execution::start(*operation);
    } else {
      signal(std::move(this->value), std::forward<A>(args)...);
    }
  }

private:
  [[no_unique_address]] Fn fn_;
  [[no_unique_address]] typename Routing::template storage<SourceSigs> routes_;
  Arguments arguments_;
  Operations operations_;
};

template <class Selected, class Child, class Fn = void> struct let_placement {
  template <class Channel, class... E> static consteval bool forwards() {
    // A replacement may complete on a different resource on any channel.
    // Forward only when the replacement is unreachable in this environment.
    if constexpr (!std::same_as<Channel, Selected> &&
                  uniform_completion_signatures<
                      Child, forwarded_environment<E>...>()) {
      using Sigs =
          completion_signatures_of_t<Child &&, forwarded_environment<E>...>;

      return count_signatures<Selected, Sigs> == 0 &&
             count_signatures<Channel, Sigs> != 0;
    } else {
      return false;
    }
  }

  // With no selected completion this let is transparent. A reachable
  // replacement is a boundary: it can move work and emit new signatures.
  template <class... Sigs, class Attr, class E>
    requires(forwards<typename signature_parts<Sigs>::tag, const E &>() &&
             ...) &&
            requires(const Attr &attrs, const E &e) {
              attrs.shared_scheduler(shared_route<Sigs...>{},
                                     forwarded_environment<const E &>{e});
            }
  static constexpr auto shared(const Attr &attrs, const E &e) noexcept {
    return attrs.shared_scheduler(shared_route<Sigs...>{},
                                  forwarded_environment<const E &>{e});
  }

  template <class Sig, class Attr, class E>
    requires(forwards<typename signature_parts<Sig>::tag, const E &>()) &&
            requires(const Attr &attrs, const E &e) {
              {
                try_query(attrs, signature_scheduler_t<Sig>{},
                          forwarded_environment<const E &>{e})
              } noexcept -> snapshot_scheduler;
            }
  static constexpr auto route(const Attr &attrs, const E &e) noexcept {
    return try_query(attrs, signature_scheduler_t<Sig>{},
                     forwarded_environment<const E &>{e});
  }

  // Replacement instances do not exist at connect time. Their output
  // types can still prove a collision with a different input path.
  template <class Sig, class Attr, class E, class... In>
  static consteval bool collision(completion_signatures<In...>) {
    using Let = let_signature<Selected, Fn, Child &&, E>;

    using Inputs =
        matching_routes<Sig,
                        terminal_paths<typename decay_completion<In>::type,
                                       decltype(Let::for_channel(
                                           static_cast<In *>(nullptr)))>...>;

    if constexpr (requires { typename Inputs::single; }) {
      if constexpr (is_channel<Selected, typename Inputs::single>) {
        if constexpr (std::same_as<Sig, set_error_t(std::exception_ptr)>)
          return (Let::exception_collision(static_cast<In *>(nullptr)) || ...);
        else
          return false;
      }
    }

    return input_conflict<Inputs, Attr, forwarded_environment<const E &>>();
  }

  template <class Sig, class Attr, class E> static consteval bool conflict() {
    using Fwd = forwarded_environment<const E &>;
    if constexpr (uniform_completion_signatures<Child, Fwd>()) {
      using Sigs = completion_signatures_of_t<Child &&, Fwd>;
      if constexpr (count_signatures<Selected, Sigs> == 0)
        return conflicting_route<Attr, Sig, Fwd>;
      else if constexpr (valid_signatures<
                             decltype(let_signature<Selected, Fn, Child &&,
                                                    E>::make(Sigs{}))>)
        return collision<Sig, Attr, E>(Sigs{});
    }

    return false;
  }
};

template <class Tag, class Selected> struct let_adaptor {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<expression_child_t<const Self &>>;

    using Env = env_of_t<Child>;

    using Fn = std::remove_cvref_t<expression_data_t<const Self &>>;

    return completion_attrs<Env, let_placement<Selected, Child, Fn>>{
        {get_env(self.template get<1>())}};
  }

  template <sender S, movable_value F>
    requires(!std::same_as<Selected, set_stopped_t> ||
             std::invocable<std::decay_t<F>>)
  constexpr auto operator()(S &&source, F &&function) const
      noexcept(noexcept(make_sender<Tag>(std::forward<F>(function),
                                         std::forward<S>(source)))) {
    return make_sender<Tag>(std::forward<F>(function), std::forward<S>(source));
  }

  template <movable_value F>
  constexpr auto operator()(F &&function) const
      noexcept(noexcept(bind_adaptor<Tag>(std::forward<F>(function)))) {
    return bind_adaptor<Tag>(std::forward<F>(function));
  }

  template <class Self, class... E> static consteval auto signatures() {
    using Child = expression_child_t<Self>;

    using Fn = std::remove_cvref_t<expression_data_t<Self>>;

    return map_signatures(
        [](auto child) {
          return let_signature<Selected, Fn, Child, E...>::make(child);
        },
        discover_signatures<Child, forwarded_environment<E>...>());
  }

  template <class Self, class R>
  using operation =
      let_operation<Selected, std::remove_cvref_t<expression_data_t<Self>>,
                    std::remove_cvref_t<R>, expression_child_t<Self>>;

  template <class Self, receiver R>
  static constexpr auto
  connect(Self &&self, R &&receiver) noexcept(noexcept(operation<Self, R>{
      std::forward<R>(receiver), std::forward<Self>(self).template get<0>(),
      std::forward<Self>(self).template get<1>()})) {
    return operation<Self, R>{std::forward<R>(receiver),
                              std::forward<Self>(self).template get<0>(),
                              std::forward<Self>(self).template get<1>()};
  }
};

} // namespace detail

struct let_value_t : detail::let_adaptor<let_value_t, set_value_t> {};
struct let_error_t : detail::let_adaptor<let_error_t, set_error_t> {};
struct let_stopped_t : detail::let_adaptor<let_stopped_t, set_stopped_t> {};

inline constexpr let_value_t let_value{};
inline constexpr let_error_t let_error{};
inline constexpr let_stopped_t let_stopped{};

struct stopped_as_error_t {
  template <class Child> struct placement {
    template <class Channel, class... E> static consteval bool forwards() {
      if constexpr (std::same_as<Channel, set_value_t>) {
        return detail::child_channel_can_be_present<
            Channel, Child, detail::forwarded_environment<E>...>();
      } else {
        return detail::let_placement<set_stopped_t,
                                     Child>::template forwards<Channel, E...>();
      }
    }
  };

  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<detail::expression_child_t<const Self &>>;
    return detail::child_completion_attrs<placement<Child>>(self);
  }

  template <sender S, detail::movable_value E>
  constexpr auto operator()(S &&source, E &&error) const
      noexcept(noexcept(detail::make_sender<stopped_as_error_t>(
          std::forward<E>(error), std::forward<S>(source)))) {
    return detail::make_sender<stopped_as_error_t>(std::forward<E>(error),
                                                   std::forward<S>(source));
  }

  template <detail::movable_value E>
  constexpr auto operator()(E &&error) const noexcept(noexcept(
      detail::bind_adaptor<stopped_as_error_t>(std::forward<E>(error)))) {
    return detail::bind_adaptor<stopped_as_error_t>(std::forward<E>(error));
  }

  template <class S, class E>
    requires std::same_as<tag_of_t<S>, stopped_as_error_t>
  static constexpr auto
  transform_sender(set_value_t, S &&source, const E &) noexcept(
      std::is_nothrow_constructible_v<
          std::remove_cvref_t<detail::expression_data_t<S>>,
          detail::expression_data_t<S>> &&
      std::is_nothrow_constructible_v<
          std::remove_cvref_t<detail::expression_child_t<S>>,
          detail::expression_child_t<S>> &&
      std::is_nothrow_move_constructible_v<
          std::remove_cvref_t<detail::expression_data_t<S>>>) {
    using Error = std::remove_cvref_t<detail::expression_data_t<S>>;

    return let_stopped(
        std::forward<S>(source).template get<1>(),
        [error = std::forward<S>(source).template get<0>()]() mutable noexcept(
            std::is_nothrow_move_constructible_v<Error>) {
          return just_error(std::move(error));
        });
  }

  template <class Self, class... E> static consteval auto signatures() {
    using E0 = std::remove_cvref_t<detail::expression_data_t<Self>>;

    return detail::map_signatures(
        []<class... Sigs>(completion_signatures<Sigs...>) {
          return detail::merge_signatures<std::conditional_t<
              detail::is_channel<set_stopped_t, Sigs>,
              completion_signatures<set_error_t(E0),
                                    set_error_t(std::exception_ptr)>,
              completion_signatures<Sigs>>...>{};
        },
        detail::discover_signatures<detail::expression_child_t<Self>,
                                    detail::forwarded_environment<E>...>());
  }
};

inline constexpr stopped_as_error_t stopped_as_error{};

} // namespace flow::execution
