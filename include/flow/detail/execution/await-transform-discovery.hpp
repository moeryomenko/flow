#pragma once

#include <type_traits>
#include <utility>

namespace flow::execution {

// Specialize only for complete non-derivable promises with no declaration
// named await_transform, including inherited declarations.
template <class Promise>
inline constexpr bool promise_without_await_transform = false;

namespace detail {
struct transform_name_fallback {
  int await_transform;
};
template <class P> struct transform_lookup : P, transform_name_fallback {};

template <class P> consteval bool transform_name_absent() {
  using U = std::remove_cvref_t<P>;
  if constexpr (!requires { sizeof(U); })
    return false;
  else if constexpr (std::is_class_v<U> && !std::is_final_v<U> &&
                     !std::has_virtual_destructor_v<U>) {
    // An unambiguous fallback member proves ordinary lookup found no name.
    return requires { &transform_lookup<U>::await_transform; };
  } else if constexpr (std::is_class_v<U> || std::is_union_v<U>)
    return promise_without_await_transform<U>;
  else
    return false;
}

template <class T, class P>
concept transform_callable =
    requires(P &p, T &&x) { p.await_transform(std::forward<T>(x)); };

template <class T, class P>
  requires transform_callable<T, P>
constexpr decltype(auto) await_transform_operand(P &p, T &&x) noexcept(
    noexcept(p.await_transform(std::forward<T>(x)))) {
  return p.await_transform(std::forward<T>(x));
}

template <class T, class P>
  requires(!transform_callable<T, P> && transform_name_absent<P>())
constexpr T &&await_transform_operand(P &, T &&x) noexcept {
  return std::forward<T>(x);
}
} // namespace detail
} // namespace flow::execution
