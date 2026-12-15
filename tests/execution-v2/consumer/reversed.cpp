#include <sched-flow/hosted.hpp>
#include <sched-flow/sync_wait.hpp>
#include <sched-flow/v2/execution/hosted.hpp>

#include <concepts>
#include <tuple>

bool check_reversed() {
  namespace ex = sched_flow::v2::execution;

  namespace legacy = sched_flow::execution;

  static_assert(!std::same_as<ex::set_value_t, legacy::set_value_t>);

  ex::inline_scheduler scheduler;
  const auto result = sched_flow::v2::this_thread::sync_wait(
      ex::schedule(scheduler) | ex::then([]() noexcept { return 42; }));

  const auto legacy_result =
      sched_flow::this_thread::sync_wait(legacy::just(42));

  return result && std::get<0>(*result) == 42 && legacy_result &&
         std::get<0>(*legacy_result) == 42;
}
