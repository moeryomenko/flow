#include <sched-flow/execution26.hpp>

int main() {
  namespace ex = sched_flow::execution26;

  return sched_flow::this_thread26::sync_wait(
             ex::schedule(ex::get_parallel_scheduler()))
             ? 0
             : 1;
}
