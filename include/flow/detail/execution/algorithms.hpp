#pragma once

#include <flow/detail/execution/effects.hpp>
#include <flow/detail/execution/expression.hpp>

#include <concepts>
#include <exception>
#include <functional>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

namespace flow::execution {

// Flow extension. A sender may advertise a unique scheduler for a
// decayed signature when the entire channel has no uniform scheduler.
// This tag must not be forwarded through an arbitrary transformation.
template <class Signature> struct signature_scheduler_t {};

// Domain-owner promise for final subclasses: every selected transform
// is the inherited default. This never certifies a sender-tag transform.
template <class Domain> inline constexpr bool enable_passive_domain = false;

namespace detail {

template <class S>
using expression_data_t = decltype(std::declval<S>().template get<0>());

template <class S, std::size_t Index = 0>
using expression_child_t =
    decltype(std::declval<S>().template get<Index + 1>());

template <class Query> struct completion_query_channel {};

template <class Channel>
struct completion_query_channel<get_completion_scheduler_t<Channel>> {
  using type = Channel;
};

template <class Channel>
struct completion_query_channel<get_completion_domain_t<Channel>> {
  using type =
      std::conditional_t<std::same_as<Channel, void>, set_value_t, Channel>;
};

template <class Query>
concept completion_query =
    requires { typename completion_query_channel<Query>::type; };

// A route can refer into a temporary attribute object. Materialize its
// scheduler before leaving the query and keep let_* snapshots nonthrowing.
template <class T>
concept snapshot_scheduler =
    scheduler<T> &&
    std::is_nothrow_constructible_v<std::remove_cvref_t<T>, T> &&
    std::is_nothrow_copy_constructible_v<std::remove_cvref_t<T>> &&
    std::is_nothrow_move_constructible_v<std::remove_cvref_t<T>>;

// Negative evidence is separate from an absent customization. This tag
// is not forwarding: projections and adaptors must translate it explicitly.
template <class Sig> struct route_conflict {};

// Only adapters with a known inverse may answer a multi-key request.
// It must resolve to a single query on a single predecessor object.
template <class... Sigs> struct shared_route {};

// A channel query covers all possible completions with this tag. Keep
// exact route keys, including collisions after decay, until site selection.
template <class Tag> struct channel_key {
  template <class... A> using signature = Tag(std::decay_t<A>...);
};

template <class Tag, class Sigs>
using channel_keys = typename unique_list<
    gather_t<Tag, channel_key<Tag>::template signature, Sigs>>::type;

template <class Attr, class Sig, class E>
concept conflicting_route = requires(const Attr &attrs, const E &e) {
  { attrs.query(route_conflict<Sig>{}, e) } -> std::same_as<std::true_type>;
};

// Launch can mask inherited singletons while still proving a whole group.
// For other attributes a negative key rules out group fallback.
template <class Attr, class Sig, class E>
inline constexpr bool group_conflict = conflicting_route<Attr, Sig, E>;

struct no_completion_placement;

template <class Env, class Policy>
struct completion_attrs : forwarding_env<Env> {
  template <class Sig, class E>
    requires requires { requires Policy::template conflict<Sig, Env, E>(); }
  constexpr std::true_type query(route_conflict<Sig>,
                                 const E &) const noexcept {
    return {};
  }

  template <class... Sigs, class E>
    requires requires(const Env &attrs, const E &e) {
      Policy::template shared<Sigs...>(attrs, e);
    }
  constexpr auto shared_scheduler(shared_route<Sigs...>,
                                  const E &e) const noexcept {
    return Policy::template shared<Sigs...>(this->environment, e);
  }

  template <class Sig, class E>
    requires requires(const Env &attrs, const E &e) {
      Policy::template route<Sig>(attrs, e);
    }
  constexpr auto query(signature_scheduler_t<Sig>, const E &e) const noexcept {
    return Policy::template route<Sig>(this->environment, e);
  }

  template <class Query, class Fn, class... E>
  constexpr decltype(auto)
  with_projected_completion_environments(const Query &query, Fn &&fn,
                                         E &&...environments) const noexcept {
    return with_completion_environments(
        this->environment, query, std::forward<Fn>(fn),
        forwarding_env<E &&>{std::forward<E>(environments)}...);
  }

  template <forwarding_query_type Query, class... E>
    requires(!completion_query<Query>) && has_query<Env, Query, E...>
  constexpr decltype(auto) query(const Query &key, E &&...environments) const
      noexcept(noexcept(std::as_const(this->environment)
                            .query(key, std::forward<E>(environments)...))) {
    return std::as_const(this->environment)
        .query(key, std::forward<E>(environments)...);
  }

  template <class Tag, class E>
    requires requires(const Env &attrs, const E &e) {
      {
        Policy::template channel<Tag>(attrs, e)
      } noexcept -> snapshot_scheduler;
    }
  constexpr auto query(get_completion_scheduler_t<Tag>,
                       const E &e) const noexcept {
    return Policy::template channel<Tag>(std::as_const(this->environment), e);
  }

  // Dispatch uses the original forwarding rules, before deciding whether
  // a transformation lets us reuse the child's scheduler.
  template <class E>
    requires requires { typename Policy::dispatch; }
  constexpr auto query(get_completion_domain_t<>, const E &) const noexcept {
    using Raw = completion_attrs<Env, typename Policy::dispatch>;
    if constexpr (requires(const Raw &attrs, const E &e) {
                    get_completion_domain<>(attrs, e);
                  })
      return decltype(get_completion_domain<>(std::declval<const Raw &>(),
                                              std::declval<const E &>())){};
    else
      return default_domain{};
  }

  template <class Query, class... E> static consteval bool may_forward() {
    using Tag = typename completion_query_channel<Query>::type;
    if constexpr (sizeof...(E) == 1 &&
                  std::same_as<Query, get_completion_scheduler_t<Tag>> &&
                  requires { Policy::template preserves_route<Tag, E...>(); })
      return Policy::template forwards<Tag, E...>() &&
             Policy::template preserves_route<Tag, E...>();
    else
      return Policy::template forwards<Tag, E...>();
  }

  // Avoid probing launch children outside the projected environment.
  template <completion_query Query, class... E>
    requires(!std::derived_from<Policy, no_completion_placement>) &&
            (!std::same_as<Query, get_completion_domain_t<>> ||
             !requires { typename Policy::dispatch; }) &&
            requires(const Env &attrs, const Query &key, E &&...environments) {
              try_query(attrs, key,
                        forwarding_env<E &&>{std::forward<E>(environments)}...);
            } && (may_forward<Query, E...>())
  constexpr decltype(auto) query(const Query &key, E &&...environments) const
      noexcept(noexcept(try_query(this->environment, key,
                                  forwarding_env<E &&>{
                                      std::forward<E>(environments)}...))) {
    return try_query(this->environment, key,
                     forwarding_env<E &&>{std::forward<E>(environments)}...);
  }
};

template <class Env, class Policy, completion_query Query>
inline constexpr bool
    permits_query_without_arguments<completion_attrs<Env, Policy>, Query> =
        false;

struct no_completion_placement {
  template <class Channel, class... E> static consteval bool forwards() {
    return false;
  }
};

template <class Policy, class Self>
constexpr auto child_completion_attrs(const Self &self) noexcept {
  using Env = decltype(get_env(self.template get<1>()));
  return completion_attrs<Env, Policy>{{get_env(self.template get<1>())}};
}

template <class T, std::size_t I> struct capture {
  [[no_unique_address]] T value;
};

template <class Indices, class... T> struct captures;
template <std::size_t... I, class... T>
struct captures<std::index_sequence<I...>, T...> : capture<T, I>... {
  template <class F, class Self>
  constexpr decltype(auto) apply(this Self &&self, F &&fn) noexcept(
      std::is_nothrow_invocable_v<
          F, decltype(std::forward_like<Self>(self.capture<T, I>::value))...>) {
    return std::invoke(std::forward<F>(fn),
                       std::forward_like<Self>(self.capture<T, I>::value)...);
  }
};

template <class... T>
using capture_pack = captures<std::index_sequence_for<T...>, T...>;

// make_obj_using_allocator is not itself declared noexcept. Check the
// actual constructor chosen by uses_allocator_construction_args so plain
// payloads can still be connected in caller storage with an allocator query.
template <class T, class Source, class Alloc>
consteval bool nothrow_allocated_capture() {
  using Args = decltype(std::uses_allocator_construction_args<T>(
      std::declval<const Alloc &>(), std::declval<Source>()));

  // A [[no_unique_address]] member may require a separate ordinary move
  // even when its allocator-extended constructor cannot throw.
  return []<class... A>(std::tuple<A...> *) {
    return std::is_nothrow_constructible_v<T, A...> &&
           std::is_nothrow_move_constructible_v<T>;
  }(static_cast<Args *>(nullptr));
}

template <class T> struct allocated_capture {
  template <class Source, class Alloc>
  static constexpr T make(Source &&source, const Alloc &allocator) noexcept(
      nothrow_allocated_capture<T, Source, Alloc>()) {
    return std::make_obj_using_allocator<T>(allocator,
                                            std::forward<Source>(source));
  }
};

template <class... T> struct allocated_capture<capture_pack<T...>> {
  template <class Source, class Alloc>
  static constexpr capture_pack<T...>
  make(Source &&source, const Alloc &allocator) noexcept(
      (nothrow_allocated_capture<
           T, decltype(std::forward_like<Source>(std::declval<T &>())),
           Alloc>() &&
       ...)) {
    return std::forward<Source>(source).apply([&]<class... A>(A &&...args) {
      return capture_pack<T...>{{std::make_obj_using_allocator<T>(
          allocator, std::forward<A>(args))}...};
    });
  }
};

template <class T, class R>
constexpr decltype(auto) receiver_capture(T &&value,
                                          const R &receiver) noexcept([] {
  if constexpr (std::invocable<get_allocator_t, env_of_t<R>>) {
    return noexcept(allocated_capture<std::remove_cvref_t<T>>::make(
        std::declval<T>(), get_allocator(get_env(std::declval<const R &>()))));
  }

  return true;
}()) {
  if constexpr (std::invocable<get_allocator_t, env_of_t<R>>) {
    return allocated_capture<std::remove_cvref_t<T>>::make(
        std::forward<T>(value), get_allocator(get_env(receiver)));
  } else {
    return std::forward<T>(value);
  }
}

template <class Channel, class Pack> struct immediate_effects;
template <class Channel, class... A>
struct immediate_effects<Channel, capture_pack<A...>> {
  using type = effect_table<
      terminal_paths<start_site, completion_signatures<Channel(A...)>>>;
};

template <class Data, class R, class Channel> class immediate_operation {
public:
  using operation_state_concept = operation_state_tag;

  template <class D, class Receiver>
  constexpr explicit immediate_operation(
      D &&data,
      Receiver &&
          receiver) noexcept(std::is_nothrow_constructible_v<R, Receiver> &&
                             noexcept(Data(
                                 receiver_capture(std::forward<D>(data),
                                                  std::declval<const R &>()))))
      : receiver_(std::forward<Receiver>(receiver)),
        data_(receiver_capture(std::forward<D>(data), receiver_)) {}

  immediate_operation(immediate_operation &&) = delete;

  constexpr void start() & noexcept {
    std::move(data_).apply([this]<class... A>(A &&...args) noexcept {
      using Effects = typename immediate_effects<Channel, Data>::type;

      Effects::template emit<start_site>(Channel{}, std::move(receiver_),
                                         std::forward<A>(args)...);
    });
  }

private:
  [[no_unique_address]] R receiver_;
  [[no_unique_address]] Data data_;
};

template <class Tag, class Channel> struct immediate_factory {
  template <movable_value... A>
    requires(std::same_as<Channel, set_value_t> ||
             (std::same_as<Channel, set_error_t> && sizeof...(A) == 1) ||
             (std::same_as<Channel, set_stopped_t> && sizeof...(A) == 0))
  constexpr auto operator()(A &&...args) const
      noexcept(noexcept(make_sender<Tag>(capture_pack<std::decay_t<A>...>{
          {std::forward<A>(args)}...}))) {
    return make_sender<Tag>(
        capture_pack<std::decay_t<A>...>{{std::forward<A>(args)}...});
  }

  template <class Self, class... E> static consteval auto signatures() {
    return typename immediate_effects<
        Channel,
        std::remove_cvref_t<expression_data_t<Self>>>::type::signatures{};
  }

  template <class Self, class R>
  using operation =
      immediate_operation<std::remove_cvref_t<expression_data_t<Self>>,
                          std::remove_cvref_t<R>, Channel>;

  template <class Self, receiver R>
  static constexpr auto
  connect(Self &&self, R &&receiver) noexcept(noexcept(operation<Self, R>{
      std::forward<Self>(self).template get<0>(), std::forward<R>(receiver)})) {
    return operation<Self, R>{std::forward<Self>(self).template get<0>(),
                              std::forward<R>(receiver)};
  }
};

using exception_signature =
    completion_signatures<set_error_t(std::exception_ptr)>;

struct direct_completion {
  template <class Channel, class R, class... A>
  constexpr void operator()(Channel signal, R &&receiver,
                            A &&...args) const noexcept {
    signal(std::forward<R>(receiver), std::forward<A>(args)...);
  }
};

template <class R, class Fn, class Emit = direct_completion>
constexpr void try_set_value(R &receiver, Fn &&function,
                             Emit emit = {}) noexcept {
  auto invoke_and_complete = [&] {
    if constexpr (std::is_void_v<std::invoke_result_t<Fn>>) {
      std::invoke(std::forward<Fn>(function));
      emit(set_value, std::move(receiver));
    } else {
      emit(set_value, std::move(receiver),
           std::invoke(std::forward<Fn>(function)));
    }
  };
  if constexpr (std::is_nothrow_invocable_v<Fn>) {
    invoke_and_complete();
  } else {
    try {
      invoke_and_complete();
    } catch (...) {
      emit(set_error, std::move(receiver), std::current_exception());
    }
  }
}

template <class Query, class R> class read_operation {
public:
  using operation_state_concept = operation_state_tag;

  template <class Q, class Receiver>
  constexpr read_operation(Q &&query, Receiver &&receiver) noexcept(
      std::is_nothrow_constructible_v<R, Receiver> &&
      noexcept(Query(receiver_capture(std::forward<Q>(query),
                                      std::declval<const R &>()))))
      : receiver_(std::forward<Receiver>(receiver)),
        query_(receiver_capture(std::forward<Q>(query), receiver_)) {}

  read_operation(read_operation &&) = delete;

  constexpr void start() & noexcept {
    decltype(auto) environment = get_env(receiver_);
    try_set_value(receiver_,
                  [this, &environment]() noexcept(
                      std::is_nothrow_invocable_v<Query &, env_of_t<R>>)
                      -> decltype(auto) {
                    return std::invoke(
                        query_,
                        std::forward<decltype(environment)>(environment));
                  });
  }

private:
  [[no_unique_address]] R receiver_;
  [[no_unique_address]] Query query_;
};

struct read_env_factory {
  template <movable_value Query>
  constexpr auto operator()(Query &&query) const noexcept(
      noexcept(make_sender<read_env_factory>(std::forward<Query>(query)))) {
    return make_sender<read_env_factory>(std::forward<Query>(query));
  }

  template <class Self, class... E> static consteval auto signatures() {
    using Query = std::remove_cvref_t<expression_data_t<Self>>;
    if constexpr (sizeof...(E) == 0) {
      return dependent_signatures{};
    } else if constexpr (requires {
                           requires std::invocable<Query &, E...>;
                           requires(!std::is_void_v<
                                    std::invoke_result_t<Query &, E...>>);
                         }) {
      return merge_signatures<
          completion_signatures<
              value_signature<std::invoke_result_t<Query &, E...>>>,
          std::conditional_t<std::is_nothrow_invocable_v<Query &, E...>,
                             completion_signatures<>, exception_signature>>{};
    } else {
      return unavailable_signatures{};
    }
  }

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(read_operation<std::remove_cvref_t<expression_data_t<Self>>,
                              std::remove_cvref_t<R>>{
          std::forward<Self>(self).template get<0>(),
          std::forward<R>(receiver)})) {
    return read_operation<std::remove_cvref_t<expression_data_t<Self>>,
                          std::remove_cvref_t<R>>{
        std::forward<Self>(self).template get<0>(), std::forward<R>(receiver)};
  }
};

template <class R, class Data> struct unary_context {
  [[no_unique_address]] R receiver;
  [[no_unique_address]] Data data;
};

struct forwarding_policy {
  template <class R, class Data>
  static constexpr auto
  child_env(const unary_context<R, Data> &state) noexcept {
    return forwarded_environment<env_of_t<R>>{get_env(state.receiver)};
  }

  template <class R, class Data, class Channel, class... A>
  static constexpr void complete(unary_context<R, Data> &state, Channel signal,
                                 A &&...args) noexcept {
    signal(std::move(state.receiver), std::forward<A>(args)...);
  }
};

template <class R, class Data, class Policy> struct unary_receiver {
  using receiver_concept = receiver_tag;

  unary_context<R, Data> *state;

  constexpr decltype(auto) get_env() const noexcept {
    return Policy::child_env(*state);
  }

  template <class Channel, class... A>
  constexpr void deliver(Channel tag, A &&...args) noexcept {
    if constexpr (requires { typename Policy::source; }) {
      using E = decltype(get_env());
      if constexpr (declared_completion<typename Policy::source, E, Policy,
                                        Channel, A...>)
        Policy::complete(*state, tag, std::forward<A>(args)...);
    } else {
      Policy::complete(*state, tag, std::forward<A>(args)...);
    }
  }

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    deliver(execution::set_value, std::forward<A>(args)...);
  }

  template <class E> constexpr void set_error(E &&error) && noexcept {
    deliver(execution::set_error, std::forward<E>(error));
  }

  constexpr void set_stopped() && noexcept { deliver(execution::set_stopped); }
};

template <class R, class Data, class Child, class Policy>
class unary_operation {
  using child_receiver = unary_receiver<R, Data, Policy>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver, class D>
  constexpr unary_operation(
      Receiver &&receiver, D &&data,
      Child &&source) noexcept(std::is_nothrow_constructible_v<R, Receiver> &&
                               noexcept(Data(receiver_capture(
                                   std::forward<D>(data),
                                   std::declval<const R &>()))) &&
                               noexcept(execution::connect(
                                   std::forward<Child>(source),
                                   child_receiver{nullptr})))
      : state_{std::forward<Receiver>(receiver),
               receiver_capture(std::forward<D>(data), state_.receiver)},
        child_(execution::connect(std::forward<Child>(source),
                                  child_receiver{&state_})) {}

  unary_operation(unary_operation &&) = delete;

  constexpr void start() & noexcept { execution::start(child_); }

private:
  unary_context<R, Data> state_;
  connect_result_t<Child, child_receiver> child_;
};

template <class Policy, class Self, class R>
using unary_result =
    unary_operation<std::remove_cvref_t<R>,
                    std::remove_cvref_t<expression_data_t<Self>>,
                    expression_child_t<Self>, Policy>;

template <class Policy, class Self, class R>
constexpr auto
connect_unary(Self &&self,
              R &&receiver) noexcept(noexcept(unary_result<Policy, Self, R>{
    std::forward<R>(receiver), std::forward<Self>(self).template get<0>(),
    std::forward<Self>(self).template get<1>()})) {
  return unary_result<Policy, Self, R>{
      std::forward<R>(receiver), std::forward<Self>(self).template get<0>(),
      std::forward<Self>(self).template get<1>()};
}

template <class Selected, class Fn, class Sig> struct then_signature {
  using type =
      terminal_paths<predecessor_site<typename signature_parts<Sig>::tag>,
                     completion_signatures<Sig>>;
  static constexpr bool valid = true;
};

template <class Selected, class Fn, class... A>
struct then_signature<Selected, Fn, Selected(A...)> {
  static constexpr bool valid = false;
};

template <class Selected, class Fn, class... A>
  requires std::invocable<Fn, A...>
struct then_signature<Selected, Fn, Selected(A...)> {
  // A function parameter written as const T loses its top-level cv.
  // Describe that prvalue as const T&& so downstream capture checks the
  // actual copy constructor instead of assuming a nonthrowing move.
  using Result = std::invoke_result_t<Fn, A...>;
  using Forwarded =
      std::conditional_t<std::same_as<Result, std::remove_cv_t<Result>>, Result,
                         std::add_rvalue_reference_t<Result>>;
  using type = terminal_paths<
      predecessor_site<Selected>,
      merge_signatures<
          completion_signatures<value_signature<Forwarded>>,
          std::conditional_t<std::is_nothrow_invocable_v<Fn, A...>,
                             completion_signatures<>, exception_signature>>>;
  static constexpr bool valid = true;
};

template <class Selected, class Fn, class Source> struct mapped_effects;

template <class Selected, class Fn, class... Sigs>
  requires(then_signature<Selected, Fn, Sigs>::valid && ...)
struct mapped_effects<Selected, Fn, completion_signatures<Sigs...>>
    : effect_table<typename then_signature<Selected, Fn, Sigs>::type...> {
  template <class Out>
  using inputs = matching_routes<
      Out, terminal_paths<typename decay_completion<Sigs>::type,
                          typename then_signature<Selected, Fn,
                                                  Sigs>::type::signatures>...>;
};

template <class Selected, class Fn, class Source>
consteval auto then_signatures(Source) {
  using Effects = mapped_effects<Selected, Fn, Source>;
  if constexpr (requires { typename Effects::signatures; }) {
    return typename Effects::signatures{};
  } else {
    return unavailable_signatures{};
  }
}

template <class Selected, class Child> struct then_policy : forwarding_policy {
  using source = Child;
  template <class R, class Fn, class Channel, class... A>
  static constexpr void complete(unary_context<R, Fn> &state, Channel signal,
                                 A &&...args) noexcept {
    using Source =
        completion_signatures_of_t<Child, forwarded_environment<env_of_t<R>>>;

    using Effects = mapped_effects<Selected, Fn, Source>;

    auto emit = []<class Tag, class... T>(Tag tag, R &&receiver,
                                          T &&...values) noexcept {
      Effects::template emit<predecessor_site<Channel>>(
          tag, std::move(receiver), std::forward<T>(values)...);
    };
    if constexpr (std::same_as<Channel, Selected>) {
      try_set_value(
          state.receiver,
          [&]() noexcept(
              std::is_nothrow_invocable_v<Fn, A...>) -> decltype(auto) {
            return std::invoke(std::move(state.data), std::forward<A>(args)...);
          },
          emit);
    } else {
      emit(signal, std::move(state.receiver), std::forward<A>(args)...);
    }
  }
};

// Attributes are shared by every usable category. Only invert a known
// lowering when each of those categories selects it in this environment.
template <class S, class E, class Expected>
concept transforms_to = requires {
  requires std::same_as<
      std::remove_cvref_t<typename transformed_sender<S, E>::type>, Expected>;
};

template <class S, class E, class Expected>
concept uniform_transform =
    transforms_to<S &&, E, Expected> &&
    (!sender<S &> || transforms_to<S &, E, Expected>) &&
    (!sender<const S &> || transforms_to<const S &, E, Expected>) &&
    (!sender<const S &&> || transforms_to<const S &&, E, Expected>);

template <class Tag, class S>
inline constexpr bool known_route_lowering = false;

// A user transform can replace the resource even if its result has the
// original type. Check each selected step, including the receiver phase.
// A passive domain may simply inherit default_domain's implementation.
// Two inheritance paths to the same static member are unambiguous.
// A different overload set (even with a using-declaration) fails lookup.
struct default_lookup : default_domain {};

// The two Flow bulk domains either delegate to default_domain or
// lower to parallel_bulk_tag with the original child value scheduler.
// This proves value placement only. Inverse maps still require the
// actual loop type before attributing any error or stopped path.
template <class Domain> inline constexpr bool builtin_bulk_domain = false;
template <class D> struct domain_lookup : D, default_lookup {};

template <class Step, class E> consteval bool standard_steps() {
  if constexpr (Step::count == 0) {
    return true;
  } else {
    using D = typename Step::domain;

    using S = typename Step::input;

    using Tag = typename Step::tag;
    // default_domain can itself dispatch to a user-defined sender tag.
    if constexpr (has_tag_transform<Tag, S, E> &&
                  !known_route_lowering<Tag, std::remove_cvref_t<S>>)
      return false;
    if constexpr (!uses_default_transform<D> && !builtin_bulk_domain<D>) {
      if constexpr (!std::derived_from<D, default_domain>)
        return false;
      else if constexpr (std::is_final_v<D>) {
        if constexpr (!enable_passive_domain<D>)
          return false;
      } else if constexpr (!requires(const E &e) {
                             domain_lookup<D>::transform_sender(
                                 typename Step::tag{},
                                 transform_input<typename Step::input>(), e);
                           })
        return false;
    }

    return standard_steps<typename Step::continuation, E>();
  }
}

// A query borrows its environment. At connect each transparent wrapper
// returns a value, even when the receiver at the root returns a reference.
// Rebuild the entire projection before testing constrained transforms.
template <class E> using borrow_const = const E &;
template <class E, template <class> class Storage> struct route_projection {
  using type = Storage<E>;
};

template <class E, template <class> class Storage>
using projected_env_t =
    typename route_projection<std::remove_cvref_t<E>, Storage>::type;

template <class E, template <class> class Storage>
struct route_projection<forwarding_env<E>, Storage> {
  using type = forwarding_env<projected_env_t<E, Storage>>;
};

template <class Local, class E, template <class> class Storage>
struct route_projection<env<const Local &, forwarding_env<E>>, Storage> {
  using type = env<const Local &, forwarding_env<projected_env_t<E, Storage>>>;
};

template <class E, template <class> class Storage>
using route_env_t = std::remove_cvref_t<projected_env_t<E, Storage>>;

template <class S, class E, class Expected>
concept proven_transform = transforms_to<S, E, Expected> &&
                           standard_steps<sender_transformation<S, E>, E>();

template <class S, class E, class Expected>
concept route_transform =
    proven_transform<S, E, Expected> &&
    proven_transform<S, route_env_t<E, std::type_identity_t>, Expected> &&
    proven_transform<S, route_env_t<E, borrow_const>, Expected> &&
    proven_transform<S, route_env_t<E, std::add_lvalue_reference_t>, Expected>;

template <class S, class E, class Expected>
concept uniform_route_transform =
    route_transform<S &&, E, Expected> &&
    (!sender<S &> || route_transform<S &, E, Expected>) &&
    (!sender<const S &> || route_transform<const S &, E, Expected>) &&
    (!sender<const S &&> || route_transform<const S &&, E, Expected>);

template <class Expected, class S, class Env>
consteval bool same_completion_signatures() {
  if constexpr (!sender<S>) {
    return true;
  } else if constexpr (sender_in<S, Env>) {
    return std::same_as<Expected, completion_signatures_of_t<S, Env>>;
  } else {
    return false;
  }
}

template <class Child, class... E>
consteval bool uniform_completion_signatures() {
  if constexpr (sizeof...(E) == 1 && sender_in<Child &&, E...>) {
    using Expected = completion_signatures_of_t<Child &&, E...>;
    // get_env returns the same attributes for every sender category.
    return same_completion_signatures<Expected, Child &, E...>() &&
           same_completion_signatures<Expected, const Child &, E...>() &&
           same_completion_signatures<Expected, const Child &&, E...>();
  } else {
    return false;
  }
}

template <class Channel, class S, class... E>
consteval bool channel_not_known_absent() {
  if constexpr (sender_in<S, E...>) {
    return count_signatures<Channel, completion_signatures_of_t<S, E...>> != 0;
  } else {
    return true;
  }
}

template <class Channel, class Child, class... E>
consteval bool child_channel_can_be_present() {
  if constexpr (sizeof...(E) > 1) {
    return (child_channel_can_be_present<Channel, Child, E>() && ...);
  } else {
    return channel_not_known_absent<Channel, Child &&, E...>() &&
           channel_not_known_absent<Channel, Child &, E...>() &&
           channel_not_known_absent<Channel, const Child &&, E...>() &&
           channel_not_known_absent<Channel, const Child &, E...>();
  }
}

template <class Fn, class S, class... E>
consteval bool mapped_error_in_category() {
  if constexpr (!sender<S>) {
    return true;
  } else if constexpr (sender_in<S, E...>) {
    using Source = completion_signatures_of_t<S, E...>;

    using Mapped = decltype(then_signatures<set_error_t, Fn>(Source{}));
    if constexpr (valid_signatures<Mapped>) {
      return count_signatures<set_error_t, Mapped> != 0;
    } else {
      return false;
    }
  } else {
    return false;
  }
}

template <class Fn, class Child, class... E>
consteval bool mapped_error_present() {
  if constexpr (sizeof...(E) > 1) {
    // Signature discovery accepts at most one environment at a time.
    return (mapped_error_present<Fn, Child, E>() && ...);
  } else {
    // Attributes are shared by all usable cv/ref categories of the sender.
    return (sender<Child &&> || sender<Child &> || sender<const Child &&> ||
            sender<const Child &>) &&
           mapped_error_in_category<Fn, Child &&, E...>() &&
           mapped_error_in_category<Fn, Child &, E...>() &&
           mapped_error_in_category<Fn, const Child &&, E...>() &&
           mapped_error_in_category<Fn, const Child &, E...>();
  }
}

template <class Inputs, class Attr, class E> consteval bool input_conflict() {
  if constexpr (requires { typename Inputs::single; }) {
    if constexpr (std::same_as<typename Inputs::single, unknown_site>)
      return true;
    else
      return conflicting_route<Attr, typename Inputs::single, E>;
  } else {
    return Inputs::multiple;
  }
}

// Map inverts one step. A dynamic site is never a signature key and
// cannot participate in a proof of a shared predecessor resource.
template <class Child, class Map> struct inverse_placement {
  template <class Attr, class E, class First, class... Rest>
    requires(!std::same_as<First, unknown_site> &&
             (!std::same_as<Rest, unknown_site> && ...))
  static consteval auto select(route_inputs<types<First, Rest...>>) {
    using Channel = typename signature_parts<First>::tag;
    if constexpr ((std::same_as<Channel, typename signature_parts<Rest>::tag> &&
                   ...) &&
                  requires(const Attr &attrs, const E &e) {
                    get_completion_scheduler<Channel>(
                        attrs, forwarded_environment<const E &>{e});
                  })
      return get_completion_scheduler<Channel>;
    else if constexpr (sizeof...(Rest) == 0 &&
                       requires(const Attr &attrs, const E &e) {
                         try_query(attrs, signature_scheduler_t<First>{},
                                   forwarded_environment<const E &>{e});
                       })
      return signature_scheduler_t<First>{};
    else
      return shared_route<First, Rest...>{};
  }

  template <class Channel, class Attr, class E>
    requires requires(const Attr &attrs, const E &e) {
      {
        get_completion_scheduler<Channel>(attrs,
                                          forwarded_environment<const E &>{e})
      } noexcept -> snapshot_scheduler;
    }
  static constexpr auto read(get_completion_scheduler_t<Channel>,
                             const Attr &attrs, const E &e) noexcept {
    return detail::read_completion_scheduler<Channel, true>(
        attrs, forwarded_environment<const E &>{e});
  }

  template <class In, class Attr, class E>
    requires requires(const Attr &attrs, const E &e) {
      {
        try_query(attrs, signature_scheduler_t<In>{},
                  forwarded_environment<const E &>{e})
      } noexcept -> snapshot_scheduler;
    }
  static constexpr auto read(signature_scheduler_t<In> query, const Attr &attrs,
                             const E &e) noexcept {
    return try_query(attrs, query, forwarded_environment<const E &>{e});
  }

  template <class... In, class Attr, class E>
    requires(sizeof...(In) != 0) &&
            (!group_conflict<std::remove_cvref_t<Attr>, In,
                             forwarded_environment<const E &>> &&
             ...) &&
            requires(const Attr &attrs, const E &e) {
              {
                attrs.shared_scheduler(shared_route<In...>{},
                                       forwarded_environment<const E &>{e})
              } noexcept -> snapshot_scheduler;
            }
  static constexpr auto read(shared_route<In...> query, const Attr &attrs,
                             const E &e) noexcept {
    return attrs.shared_scheduler(query, forwarded_environment<const E &>{e});
  }

  template <class Out, class E> static consteval auto sources() {
    using Fwd = forwarded_environment<const E &>;
    if constexpr (uniform_completion_signatures<Child, Fwd>()) {
      return Map::template inputs<Out, E>(
          completion_signatures_of_t<Child &&, Fwd>{});
    } else {
      // Shared attributes cannot choose one sender category. An empty
      // inverse here would restore inheritance across a dynamic child.
      return route_inputs<types<unknown_site>>{};
    }
  }

  // Combine inverse images before deciding whether the routes diverge.
  template <class... Lists>
  static consteval auto combine(route_inputs<Lists>...) {
    using All = typename concatenate<Lists...>::type;
    return route_inputs<typename unique_list<All>::type>{};
  }

  template <class... Out, class Attr, class E>
    requires requires(const Attr &attrs, const E &e) {
      read(select<Attr, E>(combine(sources<Out, E>()...)), attrs, e);
    }
  static constexpr auto shared(const Attr &attrs, const E &e) noexcept {
    return read(select<Attr, E>(combine(sources<Out, E>()...)), attrs, e);
  }

  template <class Sig, class Attr, class E>
    requires requires(const Attr &attrs, const E &e) { shared<Sig>(attrs, e); }
  static constexpr auto route(const Attr &attrs, const E &e) noexcept {
    return shared<Sig>(attrs, e);
  }

  template <class Sig, class Attr, class E> static consteval bool conflict() {
    using Inputs = decltype(sources<Sig, E>());
    if constexpr (Inputs::multiple && requires(const Attr &attrs, const E &e) {
                    shared<Sig>(attrs, e);
                  })
      return false;
    else
      return input_conflict<Inputs, Attr, forwarded_environment<const E &>>();
  }
};

template <class Selected, class Fn> struct mapper_inputs {
  template <class Out, class E, class Sigs> static consteval auto inputs(Sigs) {
    using Table = mapped_effects<Selected, Fn, Sigs>;
    if constexpr (requires { typename Table::template inputs<Out>; })
      return typename Table::template inputs<Out>{};
    else
      return route_inputs<types<>>{};
  }
};

template <class Selected, class Fn, class Child>
struct mapped_placement
    : inverse_placement<Child, mapper_inputs<Selected, Fn>> {
  template <class Channel, class... E> static consteval bool forwards() {
    if constexpr (!child_channel_can_be_present<
                      Channel, Child, forwarded_environment<E>...>()) {
      return false;
    } else if constexpr (std::same_as<Channel, set_error_t> &&
                         std::same_as<Selected, set_error_t>) {
      return mapped_error_present<Fn, Child, forwarded_environment<E>...>();
    } else if constexpr (std::same_as<Channel, set_stopped_t> ||
                         std::same_as<Selected, Channel>) {
      return !std::same_as<Channel, set_stopped_t> ||
             !std::same_as<Selected, Channel>;
    } else if constexpr (std::same_as<Channel, set_error_t> &&
                         std::same_as<Selected, set_stopped_t>) {
      return std::is_nothrow_invocable_v<Fn>;
    } else if constexpr (uniform_completion_signatures<
                             Child, forwarded_environment<E>...>()) {
      using Sigs =
          completion_signatures_of_t<Child &&, forwarded_environment<E>...>;
      if constexpr (std::same_as<Channel, set_error_t>) {
        using Effects = mapped_effects<Selected, Fn, Sigs>;
        if constexpr (requires { typename Effects::signatures; }) {
          return Effects::template uniform<Channel, predecessor_site<Channel>>;
        } else {
          return false;
        }
      } else {
        return count_signatures<Selected, Sigs> == 0;
      }
    } else {
      return false;
    }
  }
};

// Use the original policy for domain selection. Only after transformation
// discovery may a wrapper reuse its own forwarding and inverse maps.
template <class Self, class Attr> struct forwarding_proof {
  // Determine the incoming domain from the unguarded forwarding map.
  // Asking Self for its scheduler here would recursively ask for this proof.
  template <class S, class E> static consteval bool unchanged() {
    using Domain = typename decltype([] {
      if constexpr (requires(const Attr &a, const E &e) {
                      get_completion_domain<>(a, e);
                    })
        return std::type_identity<decltype(get_completion_domain<>(
            std::declval<const Attr &>(), std::declval<const E &>()))>{};
      else
        return std::type_identity<default_domain>{};
    }())::type;

    using Steps = transformation<set_value_t, Domain, S, E>;
    if constexpr (Steps::valid)
      return standard_steps<Steps, E>();
    else
      return false;
  }

  template <class Env> static consteval bool all_categories() {
    return unchanged<Self &&, Env>() &&
           (!sender<Self &> || unchanged<Self &, Env>()) &&
           (!sender<const Self &> || unchanged<const Self &, Env>()) &&
           (!sender<const Self &&> || unchanged<const Self &&, Env>());
  }

  template <class Tag, class E> static consteval bool preserves_route() {
    return all_categories<std::remove_cvref_t<E>>() &&
           all_categories<route_env_t<E, std::type_identity_t>>() &&
           all_categories<route_env_t<E, borrow_const>>() &&
           all_categories<route_env_t<E, std::add_lvalue_reference_t>>();
  }
};

template <class Self, class Policy> struct guarded_placement : Policy {
  using Proof = forwarding_proof<
      Self,
      completion_attrs<env_of_t<std::remove_cvref_t<expression_child_t<Self>>>,
                       Policy>>;

  template <class Tag, class E> static consteval bool preserves_route() {
    return Proof::template preserves_route<Tag, E>();
  }

  template <class Sig, class Attr, class E> static consteval bool conflict() {
    return !preserves_route<void, E>() ||
           Policy::template conflict<Sig, Attr, E>();
  }

  template <class Sig, class Attr, class E>
    requires(preserves_route<void, E>()) &&
            requires(const Attr &a, const E &e) {
              Policy::template route<Sig>(a, e);
            }
  static constexpr auto route(const Attr &a, const E &e) noexcept {
    return Policy::template route<Sig>(a, e);
  }

  template <class... Sigs, class Attr, class E>
    requires(preserves_route<void, E>()) &&
            requires(const Attr &a, const E &e) {
              Policy::template shared<Sigs...>(a, e);
            }
  static constexpr auto shared(const Attr &a, const E &e) noexcept {
    return Policy::template shared<Sigs...>(a, e);
  }
};

template <class Tag, class Selected> struct then_adaptor {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Fn = std::remove_cvref_t<expression_data_t<const Self &>>;

    using Child = std::remove_cvref_t<expression_child_t<const Self &>>;

    using Env = env_of_t<Child>;

    return completion_attrs<
        Env, guarded_placement<Self, mapped_placement<Selected, Fn, Child>>>{
        {get_env(self.template get<1>())}};
  }

  template <sender S, movable_value F>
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
    using Fn = std::remove_cvref_t<expression_data_t<Self>>;

    return map_signatures(
        [](auto child) { return then_signatures<Selected, Fn>(child); },
        discover_signatures<expression_child_t<Self>,
                            forwarded_environment<E>...>());
  }

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(connect_unary<then_policy<Selected, expression_child_t<Self>>>(
          std::forward<Self>(self), std::forward<R>(receiver)))) {
    return connect_unary<then_policy<Selected, expression_child_t<Self>>>(
        std::forward<Self>(self), std::forward<R>(receiver));
  }
};

template <class Local, class E>
using written_environment = env<const Local &, forwarded_environment<E>>;

template <class Local> struct written_completion_environment {
  const Local &local;

  template <class E>
  constexpr auto
  project_completion_environment(E &&environment) const noexcept {
    return written_environment<Local, E &&>{
        local, forwarded_environment<E &&>{std::forward<E>(environment)}};
  }
};

template <class Env, class Projection, class Self = void>
struct projected_completion_attrs : forwarding_env<Env>, Projection {
  template <class... E> static consteval bool preserved() {
    if constexpr (std::is_void_v<Self>)
      return true;
    else {
      using Raw = projected_completion_attrs<Env, Projection>;

      return (
          forwarding_proof<Self, Raw>::template preserves_route<void, E>() &&
          ...);
    }
  }

  template <class... Sigs, class E>
    requires(preserved<E>()) &&
            requires(const Env &attrs, const Projection &p, const E &e) {
              attrs.shared_scheduler(shared_route<Sigs...>{},
                                     p.project_completion_environment(e));
            }
  constexpr auto shared_scheduler(shared_route<Sigs...> group,
                                  const E &e) const noexcept {
    return this->environment.shared_scheduler(
        group, this->project_completion_environment(e));
  }

  template <class Sig, class E>
    requires(!preserved<E>() ||
             requires(const Projection &p, const E &e) {
               requires conflicting_route<
                   Env, Sig, decltype(p.project_completion_environment(e))>;
             })
  constexpr std::true_type query(route_conflict<Sig>,
                                 const E &) const noexcept {
    return {};
  }

  template <class Sig, class E>
    requires(preserved<E>()) &&
            requires(const Env &attrs, const Projection &p, const E &e) {
              {
                try_query(attrs, signature_scheduler_t<Sig>{},
                          p.project_completion_environment(e))
              } noexcept -> snapshot_scheduler;
            }
  constexpr auto query(signature_scheduler_t<Sig> tag,
                       const E &e) const noexcept {
    return try_query(this->environment, tag,
                     this->project_completion_environment(e));
  }

  template <class Query, class Fn, class... E>
    requires(requires(const Projection &projection) {
      projection.project_completion_environment(std::declval<E>());
    } && ...)
  constexpr decltype(auto)
  with_projected_completion_environments(const Query &query, Fn &&fn,
                                         E &&...environments) const noexcept {
    return with_completion_environments(
        this->environment, query, std::forward<Fn>(fn),
        this->project_completion_environment(std::forward<E>(environments))...);
  }

  template <forwarding_query_type Query, class... E>
    requires(!completion_query<Query>) && has_query<Env, Query, E...>
  constexpr decltype(auto) query(const Query &tag, E &&...environments) const
      noexcept(noexcept(std::as_const(this->environment)
                            .query(tag, std::forward<E>(environments)...))) {
    return std::as_const(this->environment)
        .query(tag, std::forward<E>(environments)...);
  }

  template <completion_query Query, class... E>
    requires(sizeof...(E) != 0) &&
            requires(const Env &attrs, const Query &tag,
                     const Projection &projection) {
              try_query(attrs, tag,
                        projection.project_completion_environment(
                            std::declval<E>())...);
            } &&
            (!std::same_as<
                 Query, get_completion_scheduler_t<
                            typename completion_query_channel<Query>::type>> ||
             preserved<E...>())
  constexpr decltype(auto) query(const Query &tag, E &&...environments) const
      noexcept(noexcept(try_query(this->environment, tag,
                                  this->project_completion_environment(
                                      std::forward<E>(environments))...))) {
    return try_query(
        this->environment, tag,
        this->project_completion_environment(std::forward<E>(environments))...);
  }
};

template <class Env, class Projection, class Self>
inline constexpr bool projects_completion_environment<
    projected_completion_attrs<Env, Projection, Self>> = true;

struct write_policy : forwarding_policy {
  template <class R, class Local>
  static constexpr auto
  child_env(const unary_context<R, Local> &state) noexcept {
    return written_environment<Local, env_of_t<R>>{
        state.data,
        forwarded_environment<env_of_t<R>>{get_env(state.receiver)}};
  }
};

struct write_env_adaptor {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Env = decltype(get_env(self.template get<1>()));

    using Local = std::remove_cvref_t<expression_data_t<const Self &>>;

    return projected_completion_attrs<
        Env, written_completion_environment<Local>, Self>{
        {get_env(self.template get<1>())}, {self.template get<0>()}};
  }

  template <sender S, movable_value E>
  constexpr auto operator()(S &&source, E &&environment) const
      noexcept(noexcept(make_sender<write_env_adaptor>(
          std::forward<E>(environment), std::forward<S>(source)))) {
    return make_sender<write_env_adaptor>(std::forward<E>(environment),
                                          std::forward<S>(source));
  }

  template <movable_value E>
  constexpr auto operator()(E &&environment) const noexcept(
      noexcept(bind_adaptor<write_env_adaptor>(std::forward<E>(environment)))) {
    return bind_adaptor<write_env_adaptor>(std::forward<E>(environment));
  }

  template <class Self, class... E> static consteval auto signatures() {
    using Local = std::remove_cvref_t<expression_data_t<Self>>;

    return discover_signatures<expression_child_t<Self>,
                               written_environment<Local, E>...>();
  }

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(connect_unary<write_policy>(std::forward<Self>(self),
                                           std::forward<R>(receiver)))) {
    return connect_unary<write_policy>(std::forward<Self>(self),
                                       std::forward<R>(receiver));
  }
};

} // namespace detail

struct just_t : detail::immediate_factory<just_t, set_value_t> {};
struct just_error_t : detail::immediate_factory<just_error_t, set_error_t> {};
struct just_stopped_t
    : detail::immediate_factory<just_stopped_t, set_stopped_t> {};

inline constexpr just_t just{};
inline constexpr just_error_t just_error{};
inline constexpr just_stopped_t just_stopped{};
inline constexpr detail::read_env_factory read_env{};
inline constexpr detail::write_env_adaptor write_env{};

struct then_t : detail::then_adaptor<then_t, set_value_t> {};
struct upon_error_t : detail::then_adaptor<upon_error_t, set_error_t> {};
struct upon_stopped_t : detail::then_adaptor<upon_stopped_t, set_stopped_t> {};

inline constexpr then_t then{};
inline constexpr upon_error_t upon_error{};
inline constexpr upon_stopped_t upon_stopped{};

namespace detail {

struct unstoppable_adaptor : sender_adaptor_closure<unstoppable_adaptor> {
  template <sender S>
  constexpr auto operator()(S &&source) const
      noexcept(noexcept(write_env(std::forward<S>(source),
                                  prop{get_stop_token, never_stop_token{}}))) {
    return write_env(std::forward<S>(source),
                     prop{get_stop_token, never_stop_token{}});
  }
};

} // namespace detail

inline constexpr detail::unstoppable_adaptor unstoppable{};

} // namespace flow::execution
