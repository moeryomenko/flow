#include <sched-flow/hosted.hpp>
#include <sched-flow/execution/hosted.hpp>
#include <sched-flow/execution.hpp>

#include <concepts>
#include <tuple>

#if __has_include(<sched-flow/v2/execution.hpp>) || \
    __has_include(<sched-flow/sync_wait.hpp>)
#error "Use a clean install prefix with only the unified execution API"
#endif

const flow::execution::schedule_t *reversed_schedule() noexcept {
  return &flow::execution::schedule;
}

const flow::execution::sync_wait_t *reversed_wait() noexcept {
  return &flow::execution::sync_wait;
}

bool check_reversed() {
  namespace ex = flow::execution;

  static_assert(std::same_as<decltype(ex::par), decltype(std::execution::par)>);

  static_assert(&ex::par == &std::execution::par);

  static_assert(&ex::seq == &std::execution::seq);

  static_assert(&ex::par_unseq == &std::execution::par_unseq);

  static_assert(&ex::unseq == &std::execution::unseq);

  static_assert(ex::sender<decltype(ex::just(42))>);

  ex::inline_scheduler scheduler;
  auto result = ex::sync_wait(ex::schedule(scheduler) |
                              ex::then([]() noexcept { return 42; }));

  return result && std::get<0>(*result) == 42;
}
