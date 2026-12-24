#include <flow/execution.hpp>
#include "coroutine-unwind.hpp"

coroutine_unwind_test::throwing_move::throwing_move(throwing_move &&) {
  throw std::runtime_error("coroutine argument");
}

// This separate translation unit lets the allocation test observe the task
// without assuming that a coroutine frame is always allocated.
void observe_task_storage(const void *) noexcept {}

// Keep erased scheduler construction opaque to the optimized test driver.
flow::execution::task_scheduler make_inline_task_scheduler() {
  return flow::execution::task_scheduler(flow::execution::inline_scheduler{});
}

flow::execution::task_scheduler
pass_task_scheduler(flow::execution::task_scheduler scheduler) {
  return scheduler;
}
