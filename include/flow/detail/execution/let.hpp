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
constexpr auto let_env(const S &source, const E &forwarded) noexcept {
  if constexpr (requires {
                  get_completion_scheduler<Channel>(get_env(source), forwarded);
                }) {
    return start_environment{detail::read_completion_scheduler<Channel, true>(
        get_env(source), forwarded)};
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
  // A domain can constrain its overload on the precise projection type.
  // Snapshot the same environment that the predecessor receiver returns.
  using Forward = forwarded_environment<E>;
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
  static constexpr auto read(const Source &s, const Forward &e) noexcept {
    if constexpr (std::same_as<K, common>) {
      return let_env<Channel>(s, e);
    } else if constexpr (std::same_as<K, conflict>) {
      using Base = decltype(let_env<Channel>(s, e));
      return conflicted_overlay<Base>{let_env<Channel>(s, e)};
    } else {
      // Signature attributes supply a resolved scheduler. Copy the
      // value before the predecessor or its attributes can be destroyed.
      return start_environment{try_query(get_env(s), K{}, e)};
    }
  }
  template <class K>
  using overlay = decltype(read<K>(std::declval<const Source &>(),
                                   std::declval<const Forward &>()));

  // Snapshot before predecessor connect moves the source. Store each
  // distinct key once, even when two signatures have the same decay.
  template <class K> struct slot {
    [[no_unique_address]] overlay<K> value;
  };
  template <class... Keys> struct table : slot<Keys>... {
    constexpr table(const Source &s, const Forward &e) noexcept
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

// Closed whitelist of expressions whose start completes inline. Inspect
// the result of domain transformation, never call a factory for metadata.
template <class T> inline constexpr bool inline_replacement = false;
template <class Tag, class Data>
inline constexpr bool inline_replacement<sender_expression<Tag, Data>> =
    std::same_as<Tag, just_t> || std::same_as<Tag, just_error_t> ||
    std::same_as<Tag, just_stopped_t> || std::same_as<Tag, read_env_factory>;

// A continuation inherits its input site only if every step is local.
// Check each child in the environment seen by its own connect. Never
// recurse into an arbitrary domain rewrite that could grow the tree.
template <class S, class E> consteval bool completes_inline();

template <class S, class E, class Actual = std::remove_cvref_t<S>>
struct inline_tree {
  static constexpr bool value = inline_replacement<Actual>;
};

template <class S, class E, class Tag, class Data, class C>
struct inline_tree<S, E, sender_expression<Tag, Data, C>> {
  using Child = expression_child_t<S>;
  static consteval bool check() {
    if constexpr (std::same_as<Tag, write_env_adaptor>)
      return completes_inline<Child, written_environment<Data, E>>();
    else if constexpr (std::same_as<Tag, then_t> ||
                       std::same_as<Tag, upon_error_t> ||
                       std::same_as<Tag, upon_stopped_t> ||
                       std::same_as<Tag, select_t> ||
                       std::same_as<Tag, into_variant_t> ||
                       std::same_as<Tag, stopped_as_optional_t>)
      return completes_inline<Child, forwarded_environment<E>>();
    else
      return false;
  }
  static constexpr bool value = check();
};

template <class S, class E> consteval bool completes_inline() {
  if constexpr (requires { typename transformed_sender<S, E>::type; }) {
    using Actual = typename transformed_sender<S, E>::type;
    if constexpr (std::same_as<std::remove_cvref_t<Actual>,
                               std::remove_cvref_t<S>>)
      return inline_tree<Actual, E>::value;
    else
      return inline_replacement<std::remove_cvref_t<Actual>>;
  } else {
    return false;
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
  // Setup errors run on the predecessor. Replacement completions can
  // migrate even if the factory has only one possible result type.
  template <class Out, class Tag, class... A>
  static consteval auto paths(Tag (*)(A...)) {
    using Key = typename decay_completion<Tag(A...)>::type;
    if constexpr (!std::same_as<Tag, Selected>) {
      return std::conditional_t<std::same_as<Out, Key>, types<Key>, types<>>{};
    } else {
      using Nested = std::invoke_result_t<Fn, std::decay_t<A> &...>;

      using Result =
          completion_signatures_of_t<Nested, nested_environment<E, A...>...>;

      using Site = std::conditional_t<
          (completes_inline<Nested, nested_environment<E, A...>>() && ...), Key,
          unknown_site>;

      using Setup = std::conditional_t<
          may_throw<Nested, A...> &&
              std::same_as<Out, set_error_t(std::exception_ptr)>,
          types<Key>, types<>>;

      using Delivered = std::conditional_t<
          terminal_paths<Site, Result>::template contains_signature<Out>,
          types<Site>, types<>>;

      return typename concatenate<Setup, Delivered>::type{};
    }
  }
};

template <class R, class Overlay, class Next> struct nested_let_receiver {
  using receiver_concept = receiver_tag;

  R *receiver;
  const Overlay *overlay;

  constexpr auto get_env() const noexcept {
    using Parent = let_parent_t<Overlay, env_of_t<R>>;

    return env<const Overlay &, Parent>{*overlay,
                                        Parent{execution::get_env(*receiver)}};
  }

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    if constexpr (declared_completion<Next, decltype(get_env()),
                                      nested_let_receiver, set_value_t, A...>)
      execution::set_value(std::move(*receiver), std::forward<A>(args)...);
  }

  template <class E> constexpr void set_error(E &&error) && noexcept {
    if constexpr (declared_completion<Next, decltype(get_env()),
                                      nested_let_receiver, set_error_t, E>)
      execution::set_error(std::move(*receiver), std::forward<E>(error));
  }

  constexpr void set_stopped() && noexcept {
    if constexpr (declared_completion<Next, decltype(get_env()),
                                      nested_let_receiver, set_stopped_t>)
      execution::set_stopped(std::move(*receiver));
  }
};

// Child connection can instantiate get_env while State is incomplete.
// Only terminal delivery needs the enclosing operation.
template <class State, class Base, class E> struct predecessor_receiver {
  using receiver_concept = receiver_tag;

  Base *base;

  constexpr forwarded_environment<E> get_env() const noexcept {
    return {execution::get_env(base->receiver())};
  }

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    static_cast<State *>(base)->complete(execution::set_value,
                                         std::forward<A>(args)...);
  }

  template <class Error> constexpr void set_error(Error &&error) && noexcept {
    static_cast<State *>(base)->complete(execution::set_error,
                                         std::forward<Error>(error));
  }

  constexpr void set_stopped() && noexcept {
    static_cast<State *>(base)->complete(execution::set_stopped);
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
      nested_let_receiver<R, let_overlay<Selected, Child, E, A...>,
                          std::invoke_result_t<Fn, std::decay_t<A> &...>>;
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
        routes_(source, forwarded_environment<E>{get_env(this->value)}),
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
    if constexpr (!declared_completion<Child, forwarded_environment<E>,
                                       let_operation, Channel, A...>) {
      return;
    } else if constexpr (std::same_as<Channel, Selected>) {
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

template <class Selected, class Child, class Fn> struct let_inputs {
  template <class Out, class E, class... In>
  static consteval auto inputs(completion_signatures<In...> sigs) {
    using Let = let_signature<Selected, Fn, Child &&, E>;
    if constexpr (valid_signatures<decltype(Let::make(sigs))>) {
      using All = typename concatenate<decltype(Let::template paths<Out>(
          static_cast<In *>(nullptr)))...>::type;

      return route_inputs<typename unique_list<All>::type>{};
    } else {
      return route_inputs<types<unknown_site>>{};
    }
  }
};

template <class Selected, class Child, class Fn = void>
struct let_placement
    : inverse_placement<Child, let_inputs<Selected, Child, Fn>> {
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
};

template <class Tag, class Selected> struct let_adaptor {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<expression_child_t<const Self &>>;

    using Env = env_of_t<Child>;

    using Fn = std::remove_cvref_t<expression_data_t<const Self &>>;

    return completion_attrs<
        Env, guarded_placement<Self, let_placement<Selected, Child, Fn>>>{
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

// The lowering and its route table must agree on setup exceptions.
template <class Error> struct convert_stop {
  Error error;
  constexpr auto
  operator()() noexcept(std::is_nothrow_move_constructible_v<Error>) {
    return just_error(std::move(error));
  }
};

} // namespace detail

struct let_value_t : detail::let_adaptor<let_value_t, set_value_t> {};
struct let_error_t : detail::let_adaptor<let_error_t, set_error_t> {};
struct let_stopped_t : detail::let_adaptor<let_stopped_t, set_stopped_t> {};

inline constexpr let_value_t let_value{};
inline constexpr let_error_t let_error{};
inline constexpr let_stopped_t let_stopped{};

namespace detail {
template <class Self, class Child, class Error> struct stop_inputs {
  using Factory = convert_stop<Error>;
  using Lowered = sender_expression<let_stopped_t, Factory, Child>;

  template <class Out, class E, class Sigs>
  static consteval auto inputs(Sigs sigs) {
    if constexpr (uniform_transform<Self, E, Lowered>)
      return let_inputs<set_stopped_t, Child, Factory>::template inputs<Out, E>(
          sigs);
    else
      return route_inputs<types<unknown_site>>{};
  }
};
} // namespace detail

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

    using Error = std::remove_cvref_t<detail::expression_data_t<const Self &>>;

    using Inputs = detail::stop_inputs<Self, Child, Error>;

    struct Policy : placement<Child>,
                    detail::inverse_placement<Child, Inputs> {};

    return detail::child_completion_attrs<Policy>(self);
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
        detail::convert_stop<Error>{std::forward<S>(source).template get<0>()});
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
