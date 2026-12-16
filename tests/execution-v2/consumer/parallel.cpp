#include <sched-flow/execution.hpp>

int main() {
  namespace ex = flow::execution;

  return flow::execution::sync_wait(ex::schedule(ex::get_parallel_scheduler()))
             ? 0
             : 1;
}
