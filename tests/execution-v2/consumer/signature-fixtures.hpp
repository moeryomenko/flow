#pragma once

#include <concepts>
#include <coroutine>
#include <exception>
#include <sched-flow/execution.hpp>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace signature_test {
namespace ex = flow::execution;
using E = ex::env<>;
using V = ex::completion_signatures<ex::set_value_t(int)>;
using Empty = ex::completion_signatures<>;
template <class... Sigs> struct leaf {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<Sigs...>{};
  }
};
using good = leaf<ex::set_value_t(int)>;
using multi = leaf<ex::set_value_t(int), ex::set_value_t(double)>;
using reverse_multi = leaf<ex::set_value_t(double), ex::set_value_t(int)>;
struct dep {
  using sender_concept = ex::sender_tag;
  template <class Self, class Env>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(
        std::conditional_t<std::is_lvalue_reference_v<Self>, int &, int>)>{};
  }
};
struct bad {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval int get_completion_signatures() {
    return 7;
  }
};
struct fallback {
  using sender_concept = ex::sender_tag;
  template <class Self> static consteval V get_completion_signatures() {
    return {};
  }
  template <class Self, class Env>
    requires std::same_as<Env, E>
  static consteval int get_completion_signatures() {
    return 42;
  }
};
struct derived_dependency : ex::dependent_sender_error {};
struct foreign_throw {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval V get_completion_signatures() {
    if constexpr (sizeof...(Env) == 0)
      throw derived_dependency{};
    else
      return {};
  }
};
// A public third-party relay, not a private detail::discover_signatures user.
template <class Child> struct relay {
  using sender_concept = ex::sender_tag;
  template <class Self, class... Env>
  static consteval auto get_completion_signatures() {
    return ex::get_completion_signatures<
        std::conditional_t<std::is_lvalue_reference_v<Self>, Child &, Child>,
        Env...>();
  }
};
template <auto> struct constant {};
template <class S, class... Env>
concept constant_query =
    requires { typename constant<ex::get_completion_signatures<S, Env...>()>; };
template <class S, class... Env>
concept alias_query =
    requires { typename ex::completion_signatures_of_t<S, Env...>; };
template <class S, class... Env>
concept exact_int = alias_query<S, Env...> &&
                    std::same_as<ex::completion_signatures_of_t<S, Env...>, V>;
template <class S, class... Env>
concept unusable = !ex::sender_in<S, Env...> && !alias_query<S, Env...>;

struct to_long {
  long operator()(int) const noexcept;
};
} // namespace signature_test
