#include <cstdio>
#include <flow/execution.hpp>
#include <type_traits>
#include <utility>

namespace ex = flow::execution;

inline int live_guards = 0;
struct guard {
  guard() noexcept { ++live_guards; }
  ~guard() { --live_guards; }
};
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
struct seed {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  auto get_env() const noexcept { return attributes<domain<0>>{}; }
};
struct intermediate {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  auto get_env() const noexcept { return attributes<domain<1>>{}; }
};
struct done {
  using sender_concept = ex::sender_tag;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  int observed;
  auto get_env() const noexcept { return ex::env<>{}; }
};
struct environment {
  start_domain query(ex::get_domain_t) const noexcept;
};
template <int I> struct domain {
  intermediate transform_sender(ex::set_value_t, const seed &,
                                const environment &,
                                const guard & = {}) const noexcept
    requires(I == 0)
  {
    return {};
  }
  intermediate transform_sender(ex::set_value_t, const intermediate &,
                                const environment &) const noexcept
    requires(I == 1)
  {
    return {};
  }
};
struct start_domain {
  done transform_sender(ex::start_t, const intermediate &,
                        const environment &) const noexcept {
    return {live_guards};
  }
  done transform_sender(ex::start_t, done x,
                        const environment &) const noexcept {
    return x;
  }
};
inline start_domain environment::query(ex::get_domain_t) const noexcept {
  return {};
}
#define FINAL_SENDER(s, e)                                                     \
  start_domain().transform_sender(                                             \
      ex::start_t(),                                                           \
      start_domain().transform_sender(                                         \
          ex::start_t(),                                                       \
          domain<1>().transform_sender(                                        \
              ex::set_value_t(),                                               \
              domain<0>().transform_sender(ex::set_value_t(), s, e), e),       \
          e),                                                                  \
      e)
static_assert(ex::sender<seed &> && ex::sender<intermediate>);
static_assert(ex::sender<done>);
static_assert(noexcept(domain<0>()) && noexcept(domain<1>()) &&
              noexcept(start_domain()));
static_assert(noexcept(FINAL_SENDER(std::declval<seed &>(),
                                    std::declval<const environment &>())));
#if !defined(REPRO_LITERAL_ONLY)
static_assert(std::is_same_v<decltype(ex::transform_sender(
                                 std::declval<seed &>(),
                                 std::declval<const environment &>())),
                             done>);
#endif
int main() {
  seed s;

  environment e;
  const auto literal = FINAL_SENDER(s, e);
  const int after_literal = live_guards;
#if defined(REPRO_LITERAL_ONLY)
  std::printf("literal_observed=%d after_literal=%d\n", literal.observed,
              after_literal);
  return literal.observed != 1 || after_literal;
#else
  const auto actual = ex::transform_sender(s, e);

  const int after_actual = live_guards;
  std::printf("literal_observed=%d actual_observed=%d after_literal=%d "
              "after_actual=%d\n",
              literal.observed, actual.observed, after_literal, after_actual);

  return literal.observed != 1 || actual.observed != literal.observed ||
         after_literal || after_actual;
#endif
}
