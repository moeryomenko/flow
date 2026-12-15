#include <sched-flow/hosted.hpp>
#include <sched-flow/execution26/hosted.hpp>

#include <tuple>

bool check_reversed() {
  namespace ex = sched_flow::execution26;

  ex::inline_scheduler scheduler;
  const auto result = sched_flow::this_thread26::sync_wait(
      ex::schedule(scheduler) | ex::then([]() noexcept { return 42; }));

  return result && std::get<0>(*result) == 42;
}
