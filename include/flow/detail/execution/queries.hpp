#pragma once

#include <flow/stop_token.hpp>

#include <concepts>
#include <cstddef>
#include <functional>
#include <stop_token>
#include <tuple>
#include <type_traits>
#include <utility>

namespace flow::execution {

using flow::inplace_stop_callback;
using flow::inplace_stop_source;
using flow::inplace_stop_token;
using flow::never_stop_token;
using std::nostopstate;
using std::nostopstate_t;
using std::stop_callback;
using std::stop_source;
using std::stop_token;

namespace detail {

template <class Token> struct callback_type {
  template <class Fn> using type = Token::template callback_type<Fn>;
};

template <> struct callback_type<std::stop_token> {
  template <class Fn> using type = std::stop_callback<Fn>;
};

template <class T>
concept queryable = std::destructible<T>;

} // namespace detail

template <class Token, class Fn>
  requires(std::same_as<Token, std::stop_token> ||
           requires { typename Token::template callback_type<Fn>; })
using stop_callback_for_t = detail::callback_type<Token>::template type<Fn>;

template <class Token>
concept stoppable_token =
    std::same_as<Token, std::stop_token> || flow::stoppable_token<Token>;

template <class Token>
concept unstoppable_token = flow::unstoppable_token<Token>;

struct forwarding_query_t {
  template <class Q> constexpr bool operator()(Q &&q) const noexcept;
};

inline constexpr forwarding_query_t forwarding_query{};

template <class Q>
constexpr bool forwarding_query_t::operator()(Q &&q) const noexcept {
  if constexpr (requires { std::forward<Q>(q).query(forwarding_query); }) {
    static_assert(noexcept(std::forward<Q>(q).query(forwarding_query)));

    static_assert(
        std::same_as<decltype(std::forward<Q>(q).query(forwarding_query)),
                     bool>);

    return std::forward<Q>(q).query(forwarding_query);
  } else {
    return std::derived_from<std::remove_cvref_t<Q>, forwarding_query_t>;
  }
}

namespace detail {

template <class Q>
concept forwarding_query_type = requires { requires forwarding_query(Q{}); };

template <class E, class Q, class... A>
concept has_query = requires(const E &e, const Q &q, A &&...args) {
  std::as_const(e).query(q, std::forward<A>(args)...);
};

template <class E, class Q, class... A>
concept has_query_for_tag = requires(const E &e, A &&...args) {
  std::as_const(e).query(Q(), std::forward<A>(args)...);
};

template <class E, class Q, class... A>
concept has_query_for_named_tag = requires(const E &e, Q &q, A &&...args) {
  std::as_const(e).query(q, std::forward<A>(args)...);
};

template <class Alloc>
concept simple_allocator = requires(Alloc alloc, std::size_t n) {
  { *alloc.allocate(n) } -> std::same_as<typename Alloc::value_type &>;
  alloc.deallocate(alloc.allocate(n), n);
} && std::copy_constructible<Alloc> && std::equality_comparable<Alloc>;

template <class E, class Q>
inline constexpr bool permits_query_without_arguments = true;

template <class E, class Q, class... A>
  requires(has_query<E, Q, A...> ||
           (permits_query_without_arguments<std::remove_cvref_t<E>, Q> &&
            has_query<E, Q>))
constexpr decltype(auto) try_query(const E &e, const Q &q,
                                   A &&...args) noexcept([] {
  if constexpr (has_query<E, Q, A...>) {
    return noexcept(std::declval<const std::remove_reference_t<E> &>().query(
        std::declval<const Q &>(), std::declval<A>()...));
  } else {
    return noexcept(std::declval<const std::remove_reference_t<E> &>().query(
        std::declval<const Q &>()));
  }
}()) {
  if constexpr (has_query<E, Q, A...>) {
    return std::as_const(e).query(q, std::forward<A>(args)...);
  } else {
    return std::as_const(e).query(q);
  }
}

template <class E> struct forwarding_env {
  E environment;

  template <forwarding_query_type Q, class... A>
    requires has_query<E, Q, A...>
  constexpr decltype(auto) query(const Q &q, A &&...args) const noexcept(
      noexcept(std::as_const(environment).query(q, std::forward<A>(args)...))) {
    return std::as_const(environment).query(q, std::forward<A>(args)...);
  }
};

template <class E, class Q>
inline constexpr bool permits_query_without_arguments<forwarding_env<E>, Q> =
    permits_query_without_arguments<std::remove_cvref_t<E>, Q>;

} // namespace detail

template <class QueryTag, class ValueType> class prop {
public:
  template <class Q, class V>
    requires std::constructible_from<QueryTag, Q> &&
                 std::constructible_from<ValueType, V>
  constexpr prop(Q &&query, V &&value) noexcept(
      std::is_nothrow_constructible_v<QueryTag, Q> &&
      std::is_nothrow_constructible_v<ValueType, V>)
      : query_(std::forward<Q>(query)), value_(std::forward<V>(value)) {}

  prop(const prop &) = default;
  prop(prop &&) = default;
  prop &operator=(const prop &) = delete;
  prop &operator=(prop &&) = delete;

  constexpr const ValueType &query(QueryTag, auto &&...) const noexcept {
    return value_;
  }

private:
  [[no_unique_address]] QueryTag query_;
  [[no_unique_address]] ValueType value_;
};

template <class Q, class V> prop(Q, V) -> prop<Q, std::unwrap_reference_t<V>>;

namespace detail {
struct joined_env_access;
}

template <detail::queryable... Envs> class env {
  friend struct detail::joined_env_access;

  template <class Q, class... A> static consteval std::size_t query_index() {
    std::size_t index = 0;
    static_cast<void>(
        ((detail::has_query_for_named_tag<Envs, Q, A...> || (++index, false)) ||
         ...));

    return index;
  }

public:
  template <class... Es>
    requires(sizeof...(Envs) == sizeof...(Es)) &&
            (std::constructible_from<Envs, Es> && ...) &&
            (!std::same_as<env, std::remove_cvref_t<Es>> && ...)
  constexpr explicit env(Es &&...environments) noexcept(
      (std::is_nothrow_constructible_v<Envs, Es> && ...))
      : environments_(std::forward<Es>(environments)...) {}

  env(const env &) = default;
  env(env &&) = default;
  env &operator=(const env &) = delete;
  env &operator=(env &&) = delete;

  template <class Q, class... A>
    requires(detail::has_query_for_tag<Envs, Q, A...> || ...)
  constexpr decltype(auto) query(Q q, A &&...args) const noexcept(
      noexcept(std::as_const(std::get<query_index<Q, A...>()>(environments_))
                   .query(q, std::forward<A>(args)...))) {
    return std::as_const(std::get<query_index<Q, A...>()>(environments_))
        .query(q, std::forward<A>(args)...);
  }

private:
  [[no_unique_address]] std::tuple<Envs...> environments_;
};

template <class... Es> env(Es...) -> env<std::unwrap_reference_t<Es>...>;

namespace detail {

struct joined_env_access {
  template <class Q, class... A, class... Envs>
  static constexpr decltype(auto) select(const env<Envs...> &joined) noexcept {
    constexpr auto index = env<Envs...>::template query_index<Q, A...>();
    return std::as_const(std::get<index>(joined.environments_));
  }

  template <class Q, class... Envs>
  static consteval bool permits(env<Envs...> *) {
    constexpr auto index = env<Envs...>::template query_index<Q>();
    if constexpr (index == sizeof...(Envs)) {
      return true;
    } else {
      using Selected = std::tuple_element_t<index, std::tuple<Envs...>>;
      return permits_query_without_arguments<std::remove_cvref_t<Selected>, Q>;
    }
  }
};

template <class... Envs, class Q>
inline constexpr bool permits_query_without_arguments<env<Envs...>, Q> =
    joined_env_access::permits<Q>(static_cast<env<Envs...> *>(nullptr));

} // namespace detail

struct get_env_t {
  template <class T>
    requires(
        !requires(const T &object) { std::as_const(object).get_env(); } ||
        requires(const T &object) {
          { std::as_const(object).get_env() } noexcept -> detail::queryable;
        })
  constexpr decltype(auto) operator()(const T &object) const noexcept {
    if constexpr (requires { object.get_env(); }) {
      return object.get_env();
    } else {
      return env<>{};
    }
  }
};

inline constexpr get_env_t get_env{};

template <class T> using env_of_t = decltype(get_env(std::declval<T>()));

namespace detail {

template <class E, class Query>
concept valid_stop_query =
    !has_query<E, Query> || requires(const E &environment, const Query &query) {
      requires noexcept(environment.query(query));
      requires stoppable_token<
          std::remove_cvref_t<decltype(environment.query(query))>>;
    };

} // namespace detail

struct get_allocator_t : forwarding_query_t {
  template <class E>
    requires detail::has_query<E, get_allocator_t>
  constexpr decltype(auto) operator()(const E &environment) const noexcept;
};

struct get_stop_token_t : forwarding_query_t {
  template <class E>
    requires detail::valid_stop_query<E, get_stop_token_t>
  constexpr decltype(auto) operator()(const E &environment) const noexcept;
};

inline constexpr get_allocator_t get_allocator{};
inline constexpr get_stop_token_t get_stop_token{};

template <class E>
  requires detail::has_query<E, get_allocator_t>
constexpr decltype(auto)
get_allocator_t::operator()(const E &environment) const noexcept {
  static_assert(noexcept(environment.query(get_allocator)));

  static_assert(
      detail::simple_allocator<
          std::remove_cvref_t<decltype(environment.query(get_allocator))>>,
      "get_allocator requires an allocator");

  return environment.query(get_allocator);
}

struct get_scheduler_allocator_t;

namespace detail {

template <class E, class Q>
concept allocator_query = requires(const E &environment, const Q &tag) {
  { std::as_const(environment).query(tag) } noexcept;
  // [expr.type] drops the reference but retains class cv-qualification.
  requires simple_allocator<
      std::remove_reference_t<decltype(std::as_const(environment).query(tag))>>;
};

template <class E>
concept scheduler_allocator_query =
    allocator_query<E, get_scheduler_allocator_t> ||
    (!has_query<E, get_scheduler_allocator_t> &&
     allocator_query<E, get_allocator_t>);

} // namespace detail

struct get_scheduler_allocator_t : forwarding_query_t {
  template <detail::scheduler_allocator_query E>
  constexpr decltype(auto) operator()(const E &environment) const noexcept;

  // A malformed selected query violates a mandate. Never try another tag.
  template <class E>
    requires(!detail::scheduler_allocator_query<E> &&
             (detail::has_query<E, get_scheduler_allocator_t> ||
              detail::has_query<E, get_allocator_t>))
  void operator()(const E &) const = delete;
};

inline constexpr get_scheduler_allocator_t get_scheduler_allocator{};

template <detail::scheduler_allocator_query E>
constexpr decltype(auto)
get_scheduler_allocator_t::operator()(const E &environment) const noexcept {
  if constexpr (detail::has_query<E, get_scheduler_allocator_t>) {
    return std::as_const(environment).query(get_scheduler_allocator);
  } else {
    return std::as_const(environment).query(get_allocator);
  }
}

template <class E>
  requires detail::valid_stop_query<E, get_stop_token_t>
constexpr decltype(auto)
get_stop_token_t::operator()(const E &environment) const noexcept {
  if constexpr (detail::has_query<E, get_stop_token_t>) {
    return environment.query(get_stop_token);
  } else {
    return never_stop_token{};
  }
}

template <class E>
using stop_token_of_t =
    std::remove_cvref_t<decltype(get_stop_token(std::declval<E>()))>;

} // namespace flow::execution
