#pragma once

#include <flow/detail/execution/await-transform-discovery.hpp>
#include <flow/detail/execution/queries.hpp>

#include <concepts>
#include <coroutine>
#include <type_traits>
#include <utility>

namespace flow::execution::detail {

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

// A failed member call can mean deleted, inaccessible or ambiguous. As for
// await_transform, a second base makes the presence of a name observable.
// A sole addressable member may simply be non-viable for this cvref.
struct operator_name_fallback {
  void operator co_await();
};
template <class T> struct operator_lookup : T, operator_name_fallback {};

template <class T> consteval bool blocked_await_member() {
  using U = std::remove_cvref_t<T>;
  if constexpr (!std::is_class_v<U> || !requires { sizeof(U); })
    return false;
  else if constexpr (std::is_final_v<U> || std::has_virtual_destructor_v<U> ||
                     requires { &U::operator co_await; })
    return false;
  else
    return !requires { &operator_lookup<U>::operator co_await; };
}

namespace await_adl_probe {
// Keep this declaration out of ordinary lookup in actual coroutine bodies.
// A viable ADL candidate with a standard conversion beats this user-defined
// conversion even if the selected call is deleted or ambiguous.
struct fallback {
  template <class T> fallback(T &&);
};
struct absent {};
absent operator co_await(fallback);
template <class T>
concept no_candidate = requires(T &&t) {
  { operator co_await(std::forward<T>(t)) } -> std::same_as<absent>;
};

// A forwarding reference gives an identity conversion for an xvalue. If
// this template wins against ADL, a non-template member with exactly the
// same object parameter also wins. A tie with a non-template free function
// selects the free function here, so no winner is inferred for that case.
namespace exact {
template <class T> absent operator co_await(T &&);
template <class T>
concept better = requires(T &&t) {
  { operator co_await(std::forward<T>(t)) } -> std::same_as<absent>;
};
} // namespace exact

template <class T> consteval bool exact_member_wins() {
  using U = std::remove_cvref_t<T>;
  if constexpr (!std::same_as<T &&, U &&> ||
                !requires { &U::operator co_await; }) {
    return false;
  } else {
    using result = decltype(std::declval<T>().operator co_await());

    using member = decltype(&U::operator co_await);

    using rvalue = result (U::*)() &&;

    using nothrow_rvalue = result (U::*)() && noexcept;

    return (std::same_as<member, rvalue> ||
            std::same_as<member, nothrow_rvalue>) &&
           exact::better<T>;
  }
}

// For an unqualified xvalue and a sole const& member, ADL must match the
// forwarding probe's identity conversion. Rule out by-value candidates
// separately, since those would tie the member. Such a candidate also
// beats the fallback conversion on const U&, even if copying is deleted.
template <class T> consteval bool exact_adl_wins() {
  using U = std::remove_cvref_t<T>;
  if constexpr (!std::same_as<T &&, U &&> ||
                !requires { &U::operator co_await; }) {
    return false;
  } else {
    using result = decltype(std::declval<T>().operator co_await());

    using member = decltype(&U::operator co_await);

    using qualified = result (U::*)() const &;

    using nothrow_qualified = result (U::*)() const & noexcept;

    return (std::same_as<member, qualified> ||
            std::same_as<member, nothrow_qualified>) &&
           !exact::better<T> && no_candidate<const U &>;
  }
}
} // namespace await_adl_probe

template <class T> decltype(auto) get_awaiter(T &&operand) {
  if constexpr (has_member_co_await<T>) {
    if constexpr ((!has_adl_co_await<T> && await_adl_probe::no_candidate<T>) ||
                  (!await_adl_probe::no_candidate<T> &&
                   await_adl_probe::exact_member_wins<T>()))
      return std::forward<T>(operand).operator co_await();
    else if constexpr (has_adl_co_await<T> &&
                       !await_adl_probe::no_candidate<T> &&
                       await_adl_probe::exact_adl_wins<T>())
      return operator co_await(std::forward<T>(operand));
    else
      return unresolved_awaiter{};
  } else if constexpr (has_adl_co_await<T>) {
    if constexpr (blocked_await_member<T>())
      return unresolved_awaiter{};
    else
      return operator co_await(std::forward<T>(operand));
  } else if constexpr (requires(T &a) { a.await_resume(); } &&
                       (blocked_await_member<T>() ||
                        !await_adl_probe::no_candidate<T>)) {
    return unresolved_awaiter{};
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

} // namespace flow::execution::detail
