#include <sched-flow/v2/execution.hpp>

int main() {
  namespace ex = sched_flow::v2::execution;

  return sched_flow::v2::this_thread::sync_wait(
             ex::schedule(ex::get_parallel_scheduler()))
             ? 0
             : 1;
}
