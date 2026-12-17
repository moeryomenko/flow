#include <sched-flow/stop_token.hpp>
#include <sched-flow/detail/native-execution.hpp>

namespace {
struct no_default_token {
  no_default_token() = delete;
  explicit no_default_token(int) noexcept {}
  template <class> struct callback_type {};
  static constexpr bool stop_requested() noexcept { return false; }
  static constexpr bool stop_possible() noexcept { return false; }
  bool operator==(const no_default_token &) const = default;
};
struct no_default_nonstatic_token {
  no_default_nonstatic_token() = delete;
  explicit no_default_nonstatic_token(int) noexcept {}
  template <class> struct callback_type {};
  constexpr bool stop_requested() const noexcept { return false; }
  constexpr bool stop_possible() const noexcept { return false; }
  bool operator==(const no_default_nonstatic_token &) const = default;
};
struct state_token {
  bool state;
  template <class> struct callback_type {};
  constexpr bool stop_requested() const noexcept { return state; }
  constexpr bool stop_possible() const noexcept { return state; }
  bool operator==(const state_token &) const = default;
};
struct static_query {
  static constexpr bool query(sched_flow::forwarding_query_t) noexcept {
    return true;
  }
};
struct no_default_query {
  no_default_query() = delete;
  constexpr bool query(sched_flow::forwarding_query_t) const noexcept {
    return true;
  }
};
struct state_query {
  bool state{};
  constexpr bool query(sched_flow::forwarding_query_t) const noexcept {
    return state;
  }
};
struct no_default_state_query {
  no_default_state_query() = delete;
  bool state;
  constexpr bool query(sched_flow::forwarding_query_t) const noexcept {
    return state;
  }
};
static_assert(sched_flow::unstoppable_token<sched_flow::never_stop_token>);
static_assert(sched_flow::unstoppable_token<no_default_token>);
static_assert(sched_flow::unstoppable_token<no_default_nonstatic_token>);
static_assert(!sched_flow::unstoppable_token<state_token>);
static_assert(
    sched_flow::native_detail::detail::forwarding_query_type<static_query>);
static_assert(
    sched_flow::native_detail::detail::forwarding_query_type<no_default_query>);
static_assert(
    !sched_flow::native_detail::detail::forwarding_query_type<state_query>);
static_assert(!sched_flow::native_detail::detail::forwarding_query_type<
              no_default_state_query>);
} // namespace

int main() { return 0; }
