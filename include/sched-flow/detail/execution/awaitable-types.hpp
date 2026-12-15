#pragma once

#include <sched-flow/detail/execution/queries.hpp>

#include <concepts>
#include <coroutine>
#include <type_traits>
#include <utility>

namespace sched_flow::v2::execution::detail {

template <class T> inline constexpr bool is_coroutine_handle = false;
template <class P>
inline constexpr bool is_coroutine_handle<std::coroutine_handle<P>> = true;

template <class T>
concept await_suspend_result =
    std::same_as<T, void> || std::same_as<T, bool> || is_coroutine_handle<T>;

template <class T, class... P>
concept awaiter = requires(
    T &object, std::coroutine_handle<std::remove_cvref_t<P>...> handle) {
  object.await_ready() ? 1 : 0;
  { object.await_suspend(handle) } -> await_suspend_result;
  object.await_resume();
};

template <class T>
concept has_member_co_await =
    requires(T &&operand) { std::forward<T>(operand).operator co_await(); };

template <class T>
concept has_adl_co_await =
    requires(T &&operand) { operator co_await(std::forward<T>(operand)); };

struct unresolved_awaiter {};

template <class T> decltype(auto) get_awaiter(T &&operand) {
  // A failed explicit probe can hide deleted or inaccessible operators or
  // ambiguous lookup or overload resolution.
  if constexpr (has_member_co_await<T> && has_adl_co_await<T>) {
    // Neither explicit call performs the combined overload resolution of
    // co_await. Leave that resolution to an actual coroutine expression.
    return unresolved_awaiter{};
  } else if constexpr (has_member_co_await<T>) {
    return std::forward<T>(operand).operator co_await();
  } else if constexpr (has_adl_co_await<T>) {
    return operator co_await(std::forward<T>(operand));
  } else {
    return std::forward<T>(operand);
  }
}

template <class T> using awaiter_t = decltype(get_awaiter(std::declval<T>()));

template <class T, class P>
concept has_as_awaitable = requires(T &&operand, P &promise) {
  std::forward<T>(operand).as_awaitable(promise);
};

template <class T, class P>
concept has_valid_as_awaitable =
    has_as_awaitable<T, P> &&
    awaiter<awaiter_t<decltype(std::declval<T>().as_awaitable(
                std::declval<P &>()))>,
            P>;

template <class P> struct member_await_transform {
  template <class T>
  constexpr decltype(auto) await_transform(T &&operand) noexcept([] {
    if constexpr (has_valid_as_awaitable<T, P>) {
      return noexcept(std::declval<T>().as_awaitable(std::declval<P &>()));
    } else {
      return true;
    }
  }()) {
    if constexpr (has_valid_as_awaitable<T, P>) {
      return std::forward<T>(operand).as_awaitable(static_cast<P &>(*this));
    } else {
      return std::forward<T>(operand);
    }
  }
};

template <class E> struct env_promise : member_await_transform<env_promise<E>> {
  const E &get_env() const noexcept;
  std::coroutine_handle<> unhandled_stopped() noexcept;
};

template <class T, class P>
decltype(auto) await_transform_operand(P &promise, T &&operand) {
  if constexpr (requires {
                  promise.await_transform(std::forward<T>(operand));
                }) {
    return promise.await_transform(std::forward<T>(operand));
  } else {
    return std::forward<T>(operand);
  }
}

template <class T> decltype(auto) await_transform_operand(T &&operand) {
  return std::forward<T>(operand);
}

template <class T, class... P>
using coroutine_awaiter_t = decltype(get_awaiter(
    await_transform_operand(std::declval<P &>()..., std::declval<T>())));

template <class T, class... P>
concept is_awaitable =
    requires { requires awaiter<coroutine_awaiter_t<T, P...>, P...>; };

template <class T, class... P>
using await_result_t =
    decltype(std::declval<coroutine_awaiter_t<T, P...> &>().await_resume());

} // namespace sched_flow::v2::execution::detail
