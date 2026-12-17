#define SCHED_FLOW_EXECUTION_PROFILE_PROBE 1
#include <sched-flow/execution.hpp>
#include <sched-flow/detail/native-execution.hpp>

#include <exception>
#include <execution>
#include <type_traits>
#include <typeinfo>

namespace {
struct dependent : std::exception {};

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
template <class Aggregate> consteval auto first(Aggregate value) {
  auto &&[... members] = value;
  return members...[0];
}
struct probe_aggregate {
  int tag;
  int data;
};
static_assert(first(probe_aggregate{42, 0}) == 42);
#endif
static_assert(std::is_execution_policy_v<
              std::remove_cvref_t<decltype(std::execution::par)>>);
static_assert(
    std::is_execution_policy_v<std::execution::parallel_unsequenced_policy>);

namespace ex = flow::execution;
using read_stop = decltype(ex::read_env(ex::get_stop_token));
static_assert(ex::dependent_sender<read_stop>);
static_assert(!ex::sender_in<read_stop>);
static_assert(ex::sender_in<read_stop, ex::env<>>);

struct no_default_token {
  no_default_token() = delete;
  explicit no_default_token(int) noexcept {}
  template <class> struct callback_type {};
  constexpr bool stop_requested() const noexcept { return false; }
  constexpr bool stop_possible() const noexcept { return false; }
  bool operator==(const no_default_token &) const = default;
};
static_assert(sched_flow::unstoppable_token<no_default_token>);

struct no_default_query {
  no_default_query() = delete;
  constexpr bool query(sched_flow::forwarding_query_t) const noexcept {
    return true;
  }
};
static_assert(sched_flow::unstoppable_token<sched_flow::never_stop_token>);
static_assert(
    sched_flow::native_detail::detail::forwarding_query_type<no_default_query>);

#if defined(SCHED_FLOW_CHECK_CONSTEXPR)
consteval int discover(bool absent) {
  if (absent) {
    throw dependent{};
  }

  return 42;
}
consteval bool qualify() {
  try {
    static_cast<void>(discover(true));
  } catch (const dependent &) {
    return discover(false) == 42;
  }

  return false;
}
static_assert(qualify());
#endif
} // namespace

int main() {
  const dependent value;
  const std::exception &erased = value;

  return typeid(erased) == typeid(dependent) ? 0 : 1;
}
