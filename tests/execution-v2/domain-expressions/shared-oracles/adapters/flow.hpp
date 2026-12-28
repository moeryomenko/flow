#pragma once
#include <flow/execution.hpp>
#include <utility>
namespace oracle_provider {
namespace ex = ::flow::execution;
inline constexpr const char *name = "flow";
using sender_tag = ex::sender_tag;
using value_tag = ex::set_value_t;
using start_tag = ex::start_t;
using domain_query = ex::get_domain_t;
using empty_env = ex::env<>;
template <class D> struct attributes {
  template <class... E>
  D query(ex::get_completion_domain_t<ex::set_value_t>,
          const E &...) const noexcept {
    return D{};
  }
};
struct api {
  using sender_tag = oracle_provider::sender_tag;
  using value_tag = oracle_provider::value_tag;
  using start_tag = oracle_provider::start_tag;
  using domain_query = oracle_provider::domain_query;
  using empty_env = oracle_provider::empty_env;
  template <class D> using attributes = oracle_provider::attributes<D>;
};
template <class S, class E>
  requires requires(S &&source, const E &env) {
    ex::transform_sender(std::forward<S>(source), env);
  }
decltype(auto) transform(S &&source, const E &env) noexcept(
    noexcept(ex::transform_sender(std::forward<S>(source), env))) {
  return ex::transform_sender(std::forward<S>(source), env);
}
} // namespace oracle_provider
