#pragma once

#include <sched-flow/detail/execution26/expression.hpp>

#include <concepts>
#include <exception>
#include <functional>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sched_flow::execution26 {

namespace detail {

template <class S>
using expression_data_t = decltype(std::declval<S>().template get<0>());

template <class S, std::size_t Index = 0>
using expression_child_t =
    decltype(std::declval<S>().template get<Index + 1>());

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

template <class T> struct allocated_capture {
  template <class Source, class Alloc>
  static constexpr T make(Source &&source, const Alloc &allocator) {
    return std::make_obj_using_allocator<T>(allocator,
                                            std::forward<Source>(source));
  }
};

template <class... T> struct allocated_capture<capture_pack<T...>> {
  template <class Source, class Alloc>
  static constexpr capture_pack<T...> make(Source &&source,
                                           const Alloc &allocator) {
    return std::forward<Source>(source).apply([&]<class... A>(A &&...args) {
      return capture_pack<T...>{{std::make_obj_using_allocator<T>(
          allocator, std::forward<A>(args))}...};
    });
  }
};

template <class T, class R>
constexpr decltype(auto) receiver_capture(
    T &&value,
    const R &receiver) noexcept(!std::invocable<get_allocator_t, env_of_t<R>>) {
  if constexpr (std::invocable<get_allocator_t, env_of_t<R>>) {
    return allocated_capture<std::remove_cvref_t<T>>::make(
        std::forward<T>(value), get_allocator(get_env(receiver)));
  } else {
    return std::forward<T>(value);
  }
}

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
      Channel()(std::move(receiver_), std::forward<A>(args)...);
    });
  }

private:
  [[no_unique_address]] R receiver_;
  [[no_unique_address]] Data data_;
};

template <class Channel, class Pack> struct immediate_signatures;
template <class Channel, class... A>
struct immediate_signatures<Channel, capture_pack<A...>> {
  using type = completion_signatures<Channel(A...)>;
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
    return typename immediate_signatures<
        Channel, std::remove_cvref_t<expression_data_t<Self>>>::type{};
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

template <class R, class Fn>
constexpr void try_set_value(R &receiver, Fn &&function) noexcept {
  auto invoke_and_complete = [&] {
    if constexpr (std::is_void_v<std::invoke_result_t<Fn>>) {
      std::invoke(std::forward<Fn>(function));
      set_value(std::move(receiver));
    } else {
      set_value(std::move(receiver), std::invoke(std::forward<Fn>(function)));
    }
  };
  if constexpr (std::is_nothrow_invocable_v<Fn>) {
    invoke_and_complete();
  } else {
    try {
      invoke_and_complete();
    } catch (...) {
      set_error(std::move(receiver), std::current_exception());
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
      throw dependent_sender_error{};
      return completion_signatures<>{};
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
      throw invalid_signatures{};
      return completion_signatures<>{};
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

template <class E> using forwarded_environment = forwarding_env<E>;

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

  template <class... A> constexpr void set_value(A &&...args) && noexcept {
    Policy::complete(*state, execution26::set_value, std::forward<A>(args)...);
  }

  template <class E> constexpr void set_error(E &&error) && noexcept {
    Policy::complete(*state, execution26::set_error, std::forward<E>(error));
  }

  constexpr void set_stopped() && noexcept {
    Policy::complete(*state, execution26::set_stopped);
  }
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
                               noexcept(execution26::connect(
                                   std::forward<Child>(source),
                                   child_receiver{nullptr})))
      : state_{std::forward<Receiver>(receiver),
               receiver_capture(std::forward<D>(data), state_.receiver)},
        child_(execution26::connect(std::forward<Child>(source),
                                    child_receiver{&state_})) {}

  unary_operation(unary_operation &&) = delete;

  constexpr void start() & noexcept { execution26::start(child_); }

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

template <class Selected> struct then_policy : forwarding_policy {
  template <class R, class Fn, class Channel, class... A>
  static constexpr void complete(unary_context<R, Fn> &state, Channel signal,
                                 A &&...args) noexcept {
    if constexpr (std::same_as<Channel, Selected>) {
      try_set_value(
          state.receiver,
          [&]() noexcept(
              std::is_nothrow_invocable_v<Fn, A...>) -> decltype(auto) {
            return std::invoke(std::move(state.data), std::forward<A>(args)...);
          });
    } else {
      signal(std::move(state.receiver), std::forward<A>(args)...);
    }
  }
};

template <class Selected, class Fn, class Sig> struct then_signature {
  using type = completion_signatures<Sig>;
  static constexpr bool valid = true;
};

template <class Selected, class Fn, class... A>
struct then_signature<Selected, Fn, Selected(A...)> {
  static constexpr bool valid = false;
};

template <class Selected, class Fn, class... A>
  requires std::invocable<Fn, A...>
struct then_signature<Selected, Fn, Selected(A...)> {
  using type = merge_signatures<
      completion_signatures<value_signature<std::invoke_result_t<Fn, A...>>>,
      std::conditional_t<std::is_nothrow_invocable_v<Fn, A...>,
                         completion_signatures<>, exception_signature>>;
  static constexpr bool valid = true;
};

template <class Selected, class Fn, class... Sigs>
consteval auto then_signatures(completion_signatures<Sigs...>) {
  if constexpr ((then_signature<Selected, Fn, Sigs>::valid && ...)) {
    return merge_signatures<
        typename then_signature<Selected, Fn, Sigs>::type...>{};
  } else {
    throw invalid_signatures{};
    return completion_signatures<>{};
  }
}

template <class Tag, class Selected> struct then_adaptor {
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
    return then_signatures<Selected,
                           std::remove_cvref_t<expression_data_t<Self>>>(
        get_completion_signatures<expression_child_t<Self>,
                                  forwarded_environment<E>...>());
  }

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(noexcept(
      connect_unary<then_policy<Selected>>(std::forward<Self>(self),
                                           std::forward<R>(receiver)))) {
    return connect_unary<then_policy<Selected>>(std::forward<Self>(self),
                                                std::forward<R>(receiver));
  }
};

template <class Local, class E>
using written_environment = env<const Local &, forwarded_environment<E>>;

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

    return get_completion_signatures<expression_child_t<Self>,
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

} // namespace sched_flow::execution26
