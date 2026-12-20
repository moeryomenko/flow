#pragma once

#include <sched-flow/detail/execution/awaitable-connect.hpp>
#include <sched-flow/detail/execution/domains.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
#if defined(_MSVC_LANG)
#if _MSVC_LANG <= 202302L
#error "The selected Sched-Flow execution profile requires C++26"
#endif
#elif __cplusplus <= 202302L
#error "The selected Sched-Flow execution profile requires C++26"
#endif
#endif

namespace flow::execution {

namespace detail {
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26) &&                              \
    !defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
#error "The strict execution profile requires C++26 packs"
#endif
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
int require_strict_execution_profile() noexcept;
#elif defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
int require_compat_execution_profile() noexcept;
#else
int require_portable_execution_profile() noexcept;
#endif
#if !defined(SCHED_FLOW_EXECUTION_PROFILE_PROBE)
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
[[maybe_unused]] static const int execution_profile_guard =
    require_strict_execution_profile();
#elif defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
[[maybe_unused]] static const int execution_profile_guard =
    require_compat_execution_profile();
#else
[[maybe_unused]] static const int execution_profile_guard =
    require_portable_execution_profile();
#endif
#endif
} // namespace detail

namespace detail {

template <class... Ts> struct types {};

template <class Sig> inline constexpr bool is_completion_signature = false;
template <class... A>
inline constexpr bool is_completion_signature<set_value_t(A...)> = true;
template <class E>
inline constexpr bool is_completion_signature<set_error_t(E)> = true;
template <>
inline constexpr bool is_completion_signature<set_stopped_t()> = true;

template <class Sig>
concept completion_signature = is_completion_signature<Sig>;

template <class Result, bool = std::is_void_v<Result>>
struct value_signature_for {
  using type = set_value_t(Result);
};

template <class Result> struct value_signature_for<Result, true> {
  using type = set_value_t();
};

template <class Result>
using value_signature = typename value_signature_for<Result>::type;

} // namespace detail

template <detail::completion_signature... Sigs> struct completion_signatures {};

struct dependent_sender_error : std::exception {};

namespace detail {

template <class T> inline constexpr bool is_signatures = false;
template <class... Sigs>
inline constexpr bool is_signatures<completion_signatures<Sigs...>> = true;

template <class T>
concept valid_signatures = is_signatures<T>;

struct invalid_signatures : std::exception {};
struct invalid_signature_result {};
struct dependent_signatures {};
struct unavailable_signatures {};

template <auto Value> struct constant_value {
  static constexpr auto value = Value;
};

template <class S, class... E>
concept has_static_signatures = requires {
  std::remove_reference_t<S>::template get_completion_signatures<S, E...>();
};

template <class S, class... E> consteval auto checked_static_signatures() {
  using Result = decltype(std::remove_reference_t<
                          S>::template get_completion_signatures<S, E...>());

  constexpr bool status = std::same_as<Result, dependent_signatures> ||
                          std::same_as<Result, unavailable_signatures>;
#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS) &&                               \
    !defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
  // A transparent relay can expose a failed query's type even when
  // evaluating that query would be ill-formed in a constant expression.
  constexpr bool relay =
      status || std::same_as<Result, invalid_signature_result>;
#else
  constexpr bool relay = false;
#endif

  if constexpr (relay) {
    return Result{};
  } else if constexpr ((valid_signatures<Result> || status) && requires {
                         typename constant_value<std::remove_reference_t<
                             S>::template get_completion_signatures<S, E...>()>;
                       }) {
    return std::remove_reference_t<S>::template get_completion_signatures<
        S, E...>();
  } else {
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
    // CHECKED-COMPLSIGS: evaluate the rejected expression first. In
    // particular, preserve the exception (and its dynamic type) it throws.
    static_cast<void>(
        std::remove_reference_t<S>::template get_completion_signatures<S,
                                                                       E...>());
#endif
    if constexpr (valid_signatures<Result> || status)
      return unavailable_signatures{};
    else
      return invalid_signature_result{};
  }
}

template <class S, class... E> struct transformed_sender {};
template <class S> struct transformed_sender<S> {
  using type = S;
};
template <class S, class E>
  requires requires {
    execution::transform_sender(std::declval<S>(), std::declval<E>());
  }
struct transformed_sender<S, E> {
  using type = decltype(execution::transform_sender(std::declval<S>(),
                                                    std::declval<E>()));
};

template <class S, class... E>
  requires(sizeof...(E) <= 1)
consteval auto discover_signatures() {
  if constexpr (requires { typename transformed_sender<S, E...>::type; }) {
    using Source = typename transformed_sender<S, E...>::type;
    if constexpr (has_static_signatures<Source, E...>) {
      return checked_static_signatures<Source, E...>();
    } else if constexpr (has_static_signatures<Source>) {
      return checked_static_signatures<Source>();
    } else if constexpr (is_awaitable<Source, env_promise<E>...>) {
      using Result = await_result_t<Source, env_promise<E>...>;

      return completion_signatures<value_signature<Result>,
                                   set_error_t(std::exception_ptr),
                                   set_stopped_t()>{};
    } else if constexpr (sizeof...(E) == 0) {
      return dependent_signatures{};
    } else {
      return unavailable_signatures{};
    }
  } else {
    return unavailable_signatures{};
  }
}

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
// Unary mapping is intentionally distinct from ordered multi-discovery.
template <class F, class Result>
consteval auto map_signatures(F map, Result result) {
  if constexpr (valid_signatures<Result>) {
    return map(result);
  } else {
    return result;
  }
}

// Query one child at a time: an actual constexpr exception or a private
// failure status stops discovery before evaluation of subsequent queries.
// All queries and the mapper are captureless. Index the pack so that each
// step need not copy the remaining callables or the accumulated results.
template <class F, class... Queries> struct ordered_signatures {
  template <std::size_t I> static consteval auto run() {
    if constexpr (I == sizeof...(Queries)) {
      // Only a successful traversal instantiates the full pack. Signature
      // sets carry no state, so the queries need not be evaluated again.
      return F{}(decltype(Queries{}()){}...);
    } else {
      using Query = Queries...[I];

      auto result = Query{}();
      if constexpr (valid_signatures<decltype(result)>)
        return run<I + 1>();
      else
        return result;
    }
  }
};

template <class F, class... Queries>
consteval auto map_signature_queries(F, Queries...) {
  return ordered_signatures<F, Queries...>::template run<0>();
}

#if !defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
// Deliberately non-constexpr. An evaluated failed public query must not
// succeed, even though its type carries the status through auto-return relays.
[[noreturn]] inline void signature_discovery_requires_environment() noexcept {
  std::terminate();
}
[[noreturn]] inline void signature_discovery_unavailable() noexcept {
  std::terminate();
}
#endif
#else
template <class F, class... Results>
consteval auto map_signatures(F map, Results... results) {
  if constexpr ((std::same_as<Results, invalid_signature_result> || ...)) {
    return invalid_signature_result{};
  } else if constexpr ((std::same_as<Results, unavailable_signatures> || ...)) {
    return unavailable_signatures{};
  } else if constexpr ((std::same_as<Results, dependent_signatures> || ...)) {
    return dependent_signatures{};
  } else {
    return map(results...);
  }
}
#endif

} // namespace detail

#if !defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
template <class S, class... E>
  requires(sizeof...(E) <= 1)
consteval auto get_completion_signatures() {
#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
  auto result = detail::discover_signatures<S, E...>();
  if constexpr (std::same_as<decltype(result), detail::dependent_signatures>) {
    detail::signature_discovery_requires_environment();
  } else if constexpr (!detail::valid_signatures<decltype(result)>) {
    detail::signature_discovery_unavailable();
  }
  return result;
#else
  return detail::discover_signatures<S, E...>();
#endif
}
#else
template <class S, class... E>
  requires(sizeof...(E) <= 1)
consteval auto get_completion_signatures() -> detail::valid_signatures auto {
  auto result = detail::discover_signatures<S, E...>();
  if constexpr (detail::valid_signatures<decltype(result)>) {
    return result;
  } else {
    if constexpr (std::same_as<decltype(result), detail::dependent_signatures>)
      throw dependent_sender_error{};
    else
      throw detail::invalid_signatures{};

    return completion_signatures<>{};
  }
}
#endif

namespace detail {
template <class S> consteval bool has_dependent_signatures() {
#if !defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
  return std::same_as<decltype(discover_signatures<S>()), dependent_signatures>;
#else
  try {
    static_cast<void>(get_completion_signatures<S>());
    return false;
  } catch (const dependent_sender_error &) {
    return true;
  }
#endif
}

template <class Sig> struct signature_parts;
template <class Tag, class... A> struct signature_parts<Tag(A...)> {
  using tag = Tag;
  using arguments = types<A...>;
  using forwarded_signature = Tag(A &&...);

  template <template <class...> class To> using apply = To<A...>;

  template <class R>
  static constexpr bool accepts = std::invocable<Tag, R, A...>;
};

template <class Sig, class R>
inline constexpr bool accepts_signature =
    signature_parts<Sig>::template accepts<R>;

template <class R, class Sigs> inline constexpr bool accepts_signatures = false;
template <class R, class... Sigs>
inline constexpr bool accepts_signatures<R, completion_signatures<Sigs...>> =
    (accepts_signature<Sigs, std::remove_cvref_t<R>> && ...);

template <class R, class Sigs>
concept receiver_of = receiver<R> && accepts_signatures<R, Sigs>;

template <class E> std::exception_ptr as_exception_ptr(E &&error) noexcept {
  if constexpr (std::same_as<std::remove_cvref_t<E>, std::exception_ptr>) {
    if (!error) {
      std::terminate();
    }

    return std::forward<E>(error);
  } else {
    try {
      if constexpr (std::same_as<std::remove_cvref_t<E>, std::error_code>) {
        return std::make_exception_ptr(std::system_error(error));
      } else {
        return std::make_exception_ptr(std::forward<E>(error));
      }
    } catch (...) {
      return std::current_exception();
    }
  }
}

} // namespace detail

template <class S, class... E>
concept sender_in =
    sender<S> && (sizeof...(E) <= 1) && (detail::queryable<E> && ...) &&
    requires {
      requires detail::valid_signatures<
          decltype(get_completion_signatures<S, E...>())>;
      typename detail::constant_value<get_completion_signatures<S, E...>()>;
    };

template <class S>
concept dependent_sender = sender<S> && requires {
  requires detail::constant_value<detail::has_dependent_signatures<S>()>::value;
};

template <class S, class... E>
  requires sender_in<S, E...>
using completion_signatures_of_t =
    decltype(get_completion_signatures<S, E...>());

namespace detail {

template <class S, class R>
concept has_member_connect = requires(S &&source, R &&receiver) {
  std::forward<S>(source).connect(std::forward<R>(receiver));
};

template <class S, class R>
using stored_await_promise =
    typename awaitable_operation<std::decay_t<S>,
                                 std::decay_t<R>>::promise_type;

template <class S, class R>
concept stored_awaitable =
    is_awaitable<std::decay_t<S>, stored_await_promise<S, R>>;

template <class S, class R>
using stored_await_value_signature =
    value_signature<std::add_rvalue_reference_t<
        await_result_t<std::decay_t<S>, stored_await_promise<S, R>>>>;

template <class S, class R>
concept awaitable_receiver =
    stored_awaitable<S, R> &&
    receiver_of<R, completion_signatures<stored_await_value_signature<S, R>,
                                         set_error_t(std::exception_ptr),
                                         set_stopped_t()>>;

template <class Expected, class... Declared>
consteval bool promises_await_value(completion_signatures<Declared...>) {
  return (
      std::same_as<Expected,
                   typename signature_parts<Declared>::forwarded_signature> ||
      ...);
}

template <class S, class Connected, class R, class E>
consteval bool inferred_await_value_matches() {
  using Source = typename transformed_sender<S, E>::type;
  if constexpr (!has_member_connect<Connected, R> &&
                !has_static_signatures<Source, E> &&
                !has_static_signatures<Source> &&
                stored_awaitable<Connected, R>) {
    // The fallback awaits the moved, decayed source under the concrete promise.
    // A receiver can accept conversions that the advertised signature omits.
    return promises_await_value<stored_await_value_signature<Connected, R>>(
        completion_signatures_of_t<S, E>{});
  } else {
    return true;
  }
}

template <class S, class R>
concept direct_connectable =
    has_member_connect<S, R> ||
    (awaitable_receiver<S, R> && requires(S &&source, R &&receiver) {
      detail::connect_awaitable(std::forward<S>(source),
                                std::forward<R>(receiver));
    });

template <class S, class R> consteval bool direct_connect_nothrow() {
  if constexpr (has_member_connect<S, R>) {
    return noexcept(std::declval<S>().connect(std::declval<R>()));
  } else {
    return false;
  }
}

template <class S, class R>
  requires direct_connectable<S, R>
constexpr decltype(auto)
connect_direct(S &&source,
               R &&receiver) noexcept(direct_connect_nothrow<S, R>()) {
  if constexpr (has_member_connect<S, R>) {
    return std::forward<S>(source).connect(std::forward<R>(receiver));
  } else {
    return detail::connect_awaitable(std::forward<S>(source),
                                     std::forward<R>(receiver));
  }
}

} // namespace detail

struct connect_t {
  template <class S, receiver R>
    requires sender_in<S, env_of_t<R>> &&
             detail::receiver_of<R,
                                 completion_signatures_of_t<S, env_of_t<R>>> &&
             (detail::inferred_await_value_matches<
                 S, typename detail::transformed_sender<S, env_of_t<R>>::type,
                 R, env_of_t<R>>()) &&
             requires(S &&source, R &&destination) {
               {
                 detail::connect_direct(
                     execution::transform_sender(std::forward<S>(source),
                                                 get_env(destination)),
                     std::forward<R>(destination))
               } -> operation_state;
             }
  constexpr decltype(auto) operator()(S &&source, R &&destination) const
      noexcept(noexcept(detail::connect_direct(
          execution::transform_sender(std::forward<S>(source),
                                      get_env(destination)),
          std::forward<R>(destination)))) {
    using Transformed =
        typename detail::transformed_sender<S, env_of_t<R>>::type;
    if constexpr (detail::has_member_connect<Transformed, R>) {
      return execution::transform_sender(std::forward<S>(source),
                                         get_env(destination))
          .connect(std::forward<R>(destination));
    } else {
      return detail::connect_awaitable(
          execution::transform_sender(std::forward<S>(source),
                                      get_env(destination)),
          std::forward<R>(destination));
    }
  }
};

inline constexpr connect_t connect{};

template <class S, class R>
using connect_result_t =
    decltype(connect(std::declval<S>(), std::declval<R>()));

namespace detail {

template <class S, class R>
concept sender_to = requires { typename connect_result_t<S, R>; };

template <class Left, class Right> struct append;
template <class... L, class... R> struct append<types<L...>, types<R...>> {
  using type = types<L..., R...>;
};

template <class... Lists> struct concatenate;
template <> struct concatenate<> {
  using type = types<>;
};
template <class First, class... Tail> struct concatenate<First, Tail...> {
  using type =
      typename append<First, typename concatenate<Tail...>::type>::type;
};

template <class Kept, class... T> struct unique_types;
template <class... K> struct unique_types<types<K...>> {
  using type = types<K...>;
};
template <class... K, class First, class... Tail>
struct unique_types<types<K...>, First, Tail...>
    : unique_types<std::conditional_t<(std::same_as<First, K> || ...),
                                      types<K...>, types<K..., First>>,
                   Tail...> {};

template <template <class...> class To, class List> struct rebind {};
template <template <class...> class To, template <class...> class From,
          class... T>
  requires requires { typename To<T...>; }
struct rebind<To, From<T...>> {
  using type = To<T...>;
};

template <template <class...> class To, class List>
using rebind_t = typename rebind<To, List>::type;

template <class List> struct unique_list;
template <class... T>
struct unique_list<types<T...>> : unique_types<types<>, T...> {};

template <class Tag, template <class...> class To, class Sig>
struct gather_one {
  using type = types<>;
};
template <class Tag, template <class...> class To, class... A>
struct gather_one<Tag, To, Tag(A...)> {};
template <class Tag, template <class...> class To, class... A>
  requires requires { typename To<A...>; }
struct gather_one<Tag, To, Tag(A...)> {
  using type = types<To<A...>>;
};

template <class Tag, template <class...> class To, class Sigs> struct gather {};
template <class Tag, template <class...> class To, class... Sigs>
  requires(requires { typename gather_one<Tag, To, Sigs>::type; } && ...)
struct gather<Tag, To, completion_signatures<Sigs...>> {
  using type =
      typename concatenate<typename gather_one<Tag, To, Sigs>::type...>::type;
};

template <class Tag, template <class...> class To, class Sigs>
using gather_t = typename gather<Tag, To, Sigs>::type;

template <class... A> using decayed_tuple = std::tuple<std::decay_t<A>...>;

struct empty_variant {
  empty_variant() = delete;
};

template <class... T> struct variant_or_empty_type {
  using type =
      rebind_t<std::variant,
               typename unique_types<types<>, std::decay_t<T>...>::type>;
};
template <> struct variant_or_empty_type<> {
  using type = empty_variant;
};

template <class... T>
using variant_or_empty = typename variant_or_empty_type<T...>::type;

template <class Tag, class Sigs>
inline constexpr std::size_t count_signatures = 0;
template <class Tag, class... Sigs>
inline constexpr std::size_t
    count_signatures<Tag, completion_signatures<Sigs...>> =
        (std::size_t{0} + ... +
         std::same_as<Tag, typename signature_parts<Sigs>::tag>);

template <class... Sigs>
using unique_signatures =
    rebind_t<completion_signatures,
             typename unique_types<types<>, Sigs...>::type>;

template <class Sigs> struct signature_list;
template <class... Sigs> struct signature_list<completion_signatures<Sigs...>> {
  using type = types<Sigs...>;
};

template <class... Sets>
using merge_signatures =
    rebind_t<completion_signatures,
             typename unique_list<typename concatenate<
                 typename signature_list<Sets>::type...>::type>::type>;

} // namespace detail

template <class S, class E = env<>,
          template <class...> class Tuple = detail::decayed_tuple,
          template <class...> class Variant = detail::variant_or_empty>
  requires sender_in<S, E>
using value_types_of_t = detail::rebind_t<
    Variant,
    detail::gather_t<set_value_t, Tuple, completion_signatures_of_t<S, E>>>;

template <class S, class E = env<>,
          template <class...> class Variant = detail::variant_or_empty>
  requires sender_in<S, E>
using error_types_of_t =
    detail::rebind_t<Variant,
                     detail::gather_t<set_error_t, std::type_identity_t,
                                      completion_signatures_of_t<S, E>>>;

template <class S, class E = env<>>
  requires sender_in<S, E>
inline constexpr bool sends_stopped =
    detail::count_signatures<set_stopped_t, completion_signatures_of_t<S, E>> !=
    0;

} // namespace flow::execution
