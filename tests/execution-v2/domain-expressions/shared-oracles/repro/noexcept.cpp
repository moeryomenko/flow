#include <cstdio>
#include <flow/execution.hpp>
#include <type_traits>
#include <utility>

namespace ex = flow::execution;

inline int moves = 0;
struct environment;
struct start_domain;
template <int> struct domain;
template <class D> struct attributes {
  template <class... E>
  D query(ex::get_completion_domain_t<ex::set_value_t>,
          const E &...) const noexcept {
    return {};
  }
};
template <int I> struct node {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  node() noexcept = default;
  node(const node &) noexcept = default;
  node(node &&) noexcept(false) { ++moves; }
  ~node() {} // Non-trivial: no latitude for trivial ABI transport copies.
  auto get_env() const noexcept { return attributes<domain<I>>{}; }
};
struct seed {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  auto get_env() const noexcept { return attributes<domain<0>>{}; }
};
struct done {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  int value;
  auto get_env() const noexcept { return ex::env<>{}; }
};
struct environment {
  start_domain query(ex::get_domain_t) const noexcept;
};
template <int I> struct domain {
  node<1> transform_sender(ex::set_value_t, const seed &,
                           const environment &) const noexcept
    requires(I == 0)
  {
    return {};
  }
  node<2> transform_sender(ex::set_value_t, node<1>,
                           const environment &) const noexcept
    requires(I == 1)
  {
    return {};
  }
  node<2> transform_sender(ex::set_value_t, const node<2> &,
                           const environment &) const noexcept
    requires(I == 2)
  {
    return {};
  }
};
struct start_domain {
  done transform_sender(ex::start_t, const node<2> &,
                        const environment &) const noexcept {
    return {42};
  }
  done transform_sender(ex::start_t, done x,
                        const environment &) const noexcept {
    return x;
  }
};
inline start_domain environment::query(ex::get_domain_t) const noexcept {
  return {};
}
// Exactly 5 calls: completion 0,1,2(fixed point), start twice.
#define FINAL_SENDER(s, e)                                                     \
  start_domain().transform_sender(                                             \
      ex::start_t(),                                                           \
      start_domain().transform_sender(                                         \
          ex::start_t(),                                                       \
          domain<2>().transform_sender(                                        \
              ex::set_value_t(),                                               \
              domain<1>().transform_sender(                                    \
                  ex::set_value_t(),                                           \
                  domain<0>().transform_sender(ex::set_value_t(), s, e), e),   \
              e),                                                              \
          e),                                                                  \
      e)
static_assert(ex::sender<seed &> && ex::sender<node<1>> && ex::sender<node<2>>);
static_assert(ex::sender<done>);
static_assert(noexcept(domain<0>()) && noexcept(domain<1>()) &&
              noexcept(domain<2>()) && noexcept(start_domain()));
static_assert(noexcept(FINAL_SENDER(std::declval<seed &>(),
                                    std::declval<const environment &>())));
#if !defined(REPRO_LITERAL_ONLY)
static_assert(std::is_same_v<decltype(ex::transform_sender(
                                 std::declval<seed &>(),
                                 std::declval<const environment &>())),
                             done>);
#endif

constexpr bool literal_noexcept = noexcept(
    FINAL_SENDER(std::declval<seed &>(), std::declval<const environment &>()));
#if !defined(REPRO_LITERAL_ONLY)
constexpr bool actual_noexcept = noexcept(ex::transform_sender(
    std::declval<seed &>(), std::declval<const environment &>()));
#if defined(REPRO_REQUIRE_CONFORMANCE)
static_assert(actual_noexcept == literal_noexcept,
              "[exec.snd.transform]/5 noexcept mismatch");
#endif
#endif
int main() {
#if defined(REPRO_LITERAL_ONLY)
  std::printf("literal_noexcept=%d\n", literal_noexcept);
  return !literal_noexcept;
#else
  std::printf("literal_noexcept=%d actual_noexcept=%d\n", literal_noexcept,
              actual_noexcept);

  return literal_noexcept != actual_noexcept;
#endif
}
