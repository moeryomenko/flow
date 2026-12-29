#pragma once

#include <flow/detail/execution/transitions.hpp>

#include <concepts>
#include <coroutine>
#include <exception>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution {

struct get_await_completion_adaptor_t : forwarding_query_t {
  template <class E>
    requires detail::has_query<E, get_await_completion_adaptor_t>
  constexpr decltype(auto) operator()(const E &environment) const noexcept;
};

inline constexpr get_await_completion_adaptor_t get_await_completion_adaptor{};

template <class E>
  requires detail::has_query<E, get_await_completion_adaptor_t>
constexpr decltype(auto) get_await_completion_adaptor_t::operator()(
    const E &environment) const noexcept {
  static_assert(noexcept(environment.query(get_await_completion_adaptor)));
  return environment.query(get_await_completion_adaptor);
}

namespace detail {

template <class S>
concept has_await_completion_adaptation = requires(S &&source) {
  get_await_completion_adaptor(get_env(source))(std::forward<S>(source));
};

template <class S> consteval bool await_adaptation_nothrow() {
  if constexpr (has_await_completion_adaptation<S>) {
    return noexcept(get_await_completion_adaptor(get_env(std::declval<S>()))(
        std::declval<S>()));
  } else {
    return true;
  }
}

template <class S>
constexpr decltype(auto)
adapt_await_completion(S &&source) noexcept(await_adaptation_nothrow<S>()) {
  if constexpr (has_await_completion_adaptation<S>) {
    return get_await_completion_adaptor(get_env(source))(
        std::forward<S>(source));
  } else {
    return std::forward<S>(source);
  }
}

template <class S, class P>
using await_transformation = decltype(execution::transform_sender(
    std::declval<S>(), get_env(std::declval<P &>())));

template <class S, class P> consteval bool await_transformation_nothrow() {
  using Transformed = await_transformation<S, P>;

  constexpr bool transform = noexcept(execution::transform_sender(
      std::declval<S>(), get_env(std::declval<P &>())));
  if constexpr (!has_await_completion_adaptation<Transformed>) {
    return transform;
  } else {
    using Adapted =
        decltype(adapt_await_completion(std::declval<Transformed>()));

    return transform && await_adaptation_nothrow<Transformed>() &&
           (std::is_reference_v<Transformed> || !std::is_reference_v<Adapted> ||
            std::is_nothrow_constructible_v<std::remove_cvref_t<Adapted>,
                                            Adapted>);
  }
}

template <class S, class P>
constexpr decltype(auto)
transform_for_await(S &&source,
                    P &promise) noexcept(await_transformation_nothrow<S, P>()) {
  using Transformed = await_transformation<S, P>;
  if constexpr (!has_await_completion_adaptation<Transformed>) {
    return execution::transform_sender(std::forward<S>(source),
                                       get_env(promise));
  } else if constexpr (std::is_reference_v<Transformed>) {
    return adapt_await_completion(
        execution::transform_sender(std::forward<S>(source), get_env(promise)));
  } else {
    return auto(adapt_await_completion(execution::transform_sender(
        std::forward<S>(source), get_env(promise))));
  }
}

template <class Sigs, bool NoValues = count_signatures<set_value_t, Sigs> == 0>
struct await_value_type {};
template <class Sigs> struct await_value_type<Sigs, true> {
  using type = void;
};
template <class Sigs>
  requires requires { typename single_value_of<Sigs>; }
struct await_value_type<Sigs, false> {
  using type = single_value_of<Sigs>;
};

template <class S, class P>
using await_value_t =
    typename await_value_type<completion_signatures_of_t<S, env_of_t<P>>>::type;

template <class S, class P>
concept single_await_value =
    sender_in<S, env_of_t<P>> && requires { typename await_value_t<S, P>; };

template <class E> struct await_receiver_environment {
  E environment;

  template <forwarding_query_type Q, class... A>
    requires std::invocable<const Q &, const std::remove_reference_t<E> &, A...>
  decltype(auto) query(const Q &tag, A &&...args) const
      noexcept(noexcept(tag(std::as_const(environment),
                            std::forward<A>(args)...))) {
    return tag(std::as_const(environment), std::forward<A>(args)...);
  }
};

template <class P, class Value> struct sender_await_receiver {
  struct unit {};
  using Stored = std::conditional_t<std::is_void_v<Value>, unit, Value>;
  using Result = std::variant<std::monostate, Stored, std::exception_ptr>;
  using receiver_concept = receiver_tag;

  Result *result;
  std::coroutine_handle<P> continuation;

  decltype(auto) get_env() const noexcept {
    return await_receiver_environment<env_of_t<P>>{
        execution::get_env(continuation.promise())};
  }

  template <class... V>
    requires std::constructible_from<Stored, V...>
  void set_value(V &&...values) && noexcept {
    auto handle = continuation;
    try {
      result->template emplace<1>(std::forward<V>(values)...);
    } catch (...) {
      result->template emplace<2>(std::current_exception());
    }

    handle.resume();
  }

  template <class Error>
    requires std::is_copy_constructible_v<std::decay_t<Error>>
  void set_error(Error &&error) && noexcept {
    auto handle = continuation;
    result->template emplace<2>(as_exception_ptr(std::forward<Error>(error)));
    handle.resume();
  }

  void set_stopped() && noexcept {
    static_cast<std::coroutine_handle<>>(
        continuation.promise().unhandled_stopped())
        .resume();
  }
};

template <bool Transform, class S, class R>
concept await_connectable =
    (Transform && sender_to<S, R>) || (!Transform && direct_connectable<S, R>);

template <bool Transform, class S, class R>
  requires await_connectable<Transform, S, R>
constexpr decltype(auto) await_connect(S &&source, R &&receiver) noexcept([] {
  if constexpr (Transform) {
    return noexcept(execution::connect(std::declval<S>(), std::declval<R>()));
  } else {
    return direct_connect_nothrow<S, R>();
  }
}()) {
  if constexpr (Transform) {
    return execution::connect(std::forward<S>(source),
                              std::forward<R>(receiver));
  } else {
    return connect_direct(std::forward<S>(source), std::forward<R>(receiver));
  }
}

template <class S, class P>
concept direct_await_value_mismatch =
    single_await_value<S, P> &&
    (!inferred_await_value_matches<
        S, S, sender_await_receiver<P, await_value_t<S, P>>, env_of_t<P>>());

template <class S, class P, bool Transform>
concept await_sender_connection =
    single_await_value<S, P> &&
    requires(P &promise) {
      {
        promise.unhandled_stopped()
      } -> std::convertible_to<std::coroutine_handle<>>;
    } &&
    receiver_of<sender_await_receiver<P, await_value_t<S, P>>,
                completion_signatures_of_t<S, env_of_t<P>>> &&
    (Transform || !direct_await_value_mismatch<S, P>) &&
    await_connectable<Transform, S,
                      sender_await_receiver<P, await_value_t<S, P>>>;

template <class S, class P, bool Transform>
  requires await_sender_connection<S, P, Transform>
class sender_awaiter {
  using Value = await_value_t<S, P>;
  using Receiver = sender_await_receiver<P, Value>;

public:
  sender_awaiter(S &&source, P &promise) noexcept(noexcept(
      await_connect<Transform>(std::forward<S>(source), Receiver{nullptr, {}})))
      : operation_(await_connect<Transform>(
            std::forward<S>(source),
            Receiver{&result_,
                     std::coroutine_handle<P>::from_promise(promise)})) {}

  static constexpr bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<P>) noexcept {
    execution::start(operation_);
  }

  Value await_resume() {
    if (result_.index() == 2) {
      std::rethrow_exception(std::get<2>(result_));
    }
    if constexpr (!std::is_void_v<Value>) {
      return std::get<1>(std::move(result_));
    }
  }

private:
  typename Receiver::Result result_;
  decltype(await_connect<Transform>(std::declval<S>(),
                                    std::declval<Receiver>())) operation_;
};

template <class S, class P>
using transformed_await_sender =
    decltype(transform_for_await(std::declval<S>(), std::declval<P &>()));

template <class S, class P>
inline constexpr bool adapt_awaited_sender =
    has_await_completion_adaptation<await_transformation<S, P>>;

enum class await_path {
  member,
  transformed_member,
  sender,
  mismatched_completion,
  passthrough,
};

// Keep explicit mixed senders on the sender protocol in promises that
// adapt senders, independently of native operator discovery.
template <class T>
concept mixed_sender_protocol =
    has_member_co_await<T> && has_adl_co_await<T> &&
    std::derived_from<typename std::remove_cvref_t<T>::sender_concept,
                      sender_tag>;

template <class T, class P> consteval await_path select_awaiter() {
  if constexpr (has_as_awaitable<T, P>) {
    return await_path::member;
  } else if constexpr (single_await_value<T, P>) {
    using Adapted = transformed_await_sender<T, P>;
    if constexpr (has_as_awaitable<Adapted, P>) {
      return await_path::transformed_member;
    } else if constexpr (!awaiter<awaiter_t<T>, P> ||
                         mixed_sender_protocol<T>) {
      constexpr bool transform = adapt_awaited_sender<T, P>;
      if constexpr (!transform && direct_await_value_mismatch<Adapted, P>) {
        return await_path::mismatched_completion;
      } else if constexpr (await_sender_connection<Adapted, P, transform>) {
        return await_path::sender;
      }
    }
  }

  return await_path::passthrough;
}

template <class T, class P> consteval bool as_awaitable_nothrow() {
  constexpr auto path = select_awaiter<T, P>();
  if constexpr (path == await_path::member) {
    return noexcept(std::declval<T>().as_awaitable(std::declval<P &>()));
  } else if constexpr (path == await_path::transformed_member) {
    return noexcept(transform_for_await(std::declval<T>(), std::declval<P &>())
                        .as_awaitable(std::declval<P &>()));
  } else if constexpr (path == await_path::sender) {
    return noexcept(sender_awaiter<transformed_await_sender<T, P>, P,
                                   adapt_awaited_sender<T, P>>(
        transform_for_await(std::declval<T>(), std::declval<P &>()),
        std::declval<P &>()));
  } else {
    return true;
  }
}

} // namespace detail

struct as_awaitable_t {
  template <class T, class P>
  constexpr decltype(auto) operator()(T &&object, P &promise) const
      noexcept(detail::as_awaitable_nothrow<T, P>()) {
    constexpr auto path = detail::select_awaiter<T, P>();
    if constexpr (path == detail::await_path::member) {
      static_assert(detail::has_valid_as_awaitable<T, P>);
      return std::forward<T>(object).as_awaitable(promise);
    } else if constexpr (path == detail::await_path::transformed_member) {
      using Adapted = detail::transformed_await_sender<T, P>;

      static_assert(detail::has_valid_as_awaitable<Adapted, P>);

      return detail::transform_for_await(std::forward<T>(object), promise)
          .as_awaitable(promise);
    } else if constexpr (path == detail::await_path::sender) {
      using Adapted = detail::transformed_await_sender<T, P>;

      return detail::sender_awaiter<Adapted, P,
                                    detail::adapt_awaited_sender<T, P>>(
          detail::transform_for_await(std::forward<T>(object), promise),
          promise);
    } else if constexpr (path == detail::await_path::mismatched_completion) {
      static_assert(path != detail::await_path::mismatched_completion,
                    "inferred awaitable completion disagrees with the "
                    "advertised value signature");
    } else {
      return std::forward<T>(object);
    }
  }
};

inline constexpr as_awaitable_t as_awaitable{};

template <detail::class_type Promise> struct with_awaitable_senders {
  template <class P>
    requires(!std::same_as<P, void>)
  void set_continuation(std::coroutine_handle<P> handle) noexcept {
    continuation_ = handle;
    if constexpr (requires(P &promise) { promise.unhandled_stopped(); }) {
      stopped_ = [](void *address) noexcept -> std::coroutine_handle<> {
        return std::coroutine_handle<P>::from_address(address)
            .promise()
            .unhandled_stopped();
      };
    } else {
      stopped_ = &terminate_stopped;
    }
  }

  std::coroutine_handle<> continuation() const noexcept {
    return continuation_;
  }
  std::coroutine_handle<> unhandled_stopped() noexcept {
    return stopped_(continuation_.address());
  }

  template <class V> decltype(auto) await_transform(V &&value) {
    return as_awaitable(std::forward<V>(value), static_cast<Promise &>(*this));
  }

private:
  [[noreturn]] static std::coroutine_handle<>
  terminate_stopped(void *) noexcept {
    std::terminate();
  }
  std::coroutine_handle<> continuation_{};
  std::coroutine_handle<> (*stopped_)(void *) noexcept = &terminate_stopped;
};

namespace detail {

template <class Sch, class E>
concept infallible_scheduler =
    scheduler<Sch> && sender_in<schedule_result_t<Sch>, E> &&
    count_signatures<set_value_t,
                     completion_signatures_of_t<schedule_result_t<Sch>, E>> ==
        1 &&
    std::same_as<value_types_of_t<schedule_result_t<Sch>, E>,
                 std::variant<std::tuple<>>> &&
    count_signatures<set_error_t,
                     completion_signatures_of_t<schedule_result_t<Sch>, E>> ==
        0 &&
    (!unstoppable_token<stop_token_of_t<E>> ||
     !sends_stopped<schedule_result_t<Sch>, E>);

template <class Sch, class S> struct unstoppable_schedule_sender;

template <scheduler Sch> struct unstoppable_scheduler {
  using scheduler_concept = scheduler_tag;
  Sch scheduler;

  auto schedule() const
      noexcept(noexcept(unstoppable(execution::schedule(scheduler)))) {
    using Source = decltype(unstoppable(execution::schedule(scheduler)));

    return unstoppable_schedule_sender<Sch, Source>{
        *this, unstoppable(execution::schedule(scheduler))};
  }
  bool operator==(const unstoppable_scheduler &) const noexcept = default;
  template <class Other>
    requires(!std::same_as<unstoppable_scheduler, Other>) &&
            requires(const Sch &a, const Other &b) { a == b; }
  bool operator==(const Other &other) const noexcept {
    return scheduler == other;
  }

  template <class Query, class Fn, class... E>
  constexpr decltype(auto)
  with_projected_completion_environments(const Query &query, Fn &&fn,
                                         E &&...environments) const noexcept {
    const auto never = prop{get_stop_token, never_stop_token{}};

    using Property = std::remove_cvref_t<decltype(never)>;

    return with_completion_environments(
        scheduler, query, std::forward<Fn>(fn),
        written_environment<Property, E>{
            never, forwarded_environment<E>{std::forward<E>(environments)}}...);
  }

  template <class Query, class... A>
    requires(!completion_query<Query>) && has_query<Sch, Query, A...>
  decltype(auto) query(const Query &tag, A &&...args) const
      noexcept(noexcept(scheduler.query(tag, std::forward<A>(args)...))) {
    return scheduler.query(tag, std::forward<A>(args)...);
  }

  template <completion_query Query, class... E>
    requires std::same_as<typename completion_query_channel<Query>::type,
                          set_value_t> &&
             requires(const Sch &source, const Query &tag) {
               try_query(
                   source, tag,
                   std::declval<written_environment<
                       prop<get_stop_token_t, never_stop_token>, E>>()...);
             }
  decltype(auto) query(const Query &tag, E &&...environments) const noexcept {
    const auto never = prop{get_stop_token, never_stop_token{}};

    using Property = std::remove_cvref_t<decltype(never)>;

    static_assert(
        noexcept(try_query(scheduler, tag,
                           written_environment<Property, E>{
                               never, forwarded_environment<E>{
                                          std::forward<E>(environments)}}...)));

    return try_query(
        scheduler, tag,
        written_environment<Property, E>{
            never, forwarded_environment<E>{std::forward<E>(environments)}}...);
  }
};

template <class Sch, class Tag>
inline constexpr bool
    permits_completion_fallback<unstoppable_scheduler<Sch>, Tag> =
        std::same_as<Tag, set_value_t> && permits_completion_fallback<Sch, Tag>;

template <class Sch>
inline constexpr bool
    projects_completion_environment<unstoppable_scheduler<Sch>> = true;

template <class Sch, completion_query Query>
inline constexpr bool
    permits_query_without_arguments<unstoppable_scheduler<Sch>, Query> = false;

template <class Sch, class S> struct unstoppable_schedule_sender {
  using sender_concept = sender_tag;
  unstoppable_scheduler<Sch> scheduler;
  S child;

  auto get_env() const noexcept { return scheduler; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return discover_signatures<decltype(std::declval<Self>().child), E...>();
  }

  template <class Self, receiver R>
  auto connect(this Self &&self, R &&receiver) noexcept(
      noexcept(execution::connect(std::forward_like<Self>(self.child),
                                  std::forward<R>(receiver)))) {
    return execution::connect(std::forward_like<Self>(self.child),
                              std::forward<R>(receiver));
  }
};

template <class E>
concept affine_environment = requires(const E &environment) {
  requires infallible_scheduler<decltype(get_start_scheduler(environment)), E>;
};

template <class S, class E> consteval bool affine_transform_nothrow() {
  using Child = expression_child_t<S>;
  if constexpr (requires { std::declval<Child>().affine(); }) {
    return noexcept(std::declval<Child>().affine());
  } else {
    return noexcept(continues_on(
        std::declval<Child>(),
        unstoppable_scheduler{get_start_scheduler(std::declval<const E &>())}));
  }
}

} // namespace detail

struct affine_t : sender_adaptor_closure<affine_t> {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    return detail::child_completion_attrs<detail::no_completion_placement>(
        self);
  }

  template <sender S>
  constexpr auto operator()(S &&source) const noexcept(noexcept(
      detail::make_sender<affine_t>(env<>{}, std::forward<S>(source)))) {
    return detail::make_sender<affine_t>(env<>{}, std::forward<S>(source));
  }

  template <class Self, class... E> static consteval auto signatures() {
    if constexpr (sizeof...(E) == 0) {
      return detail::dependent_signatures{};
    } else {
      return detail::unavailable_signatures{};
    }
  }

  template <sender S, detail::affine_environment E>
    requires std::same_as<tag_of_t<S>, affine_t>
  static constexpr decltype(auto) transform_sender(
      set_value_t, S &&source,
      const E &environment) noexcept(detail::affine_transform_nothrow<S, E>()) {
    auto &&child = std::forward<S>(source).template get<1>();
    if constexpr (requires { std::forward<decltype(child)>(child).affine(); }) {
      return std::forward<decltype(child)>(child).affine();
    } else {
      return continues_on(
          std::forward<decltype(child)>(child),
          detail::unstoppable_scheduler{get_start_scheduler(environment)});
    }
  }
};

inline constexpr affine_t affine{};

} // namespace flow::execution
