#include "hosted-scenarios.hpp"

#include <cstdio>
#include <cstdlib>

namespace sched_flow_test::hosted {

void observe(bool condition, std::source_location where) {
  if (!condition) {
    std::fprintf(stderr, "%s:%u hosted assertion failed\n", where.file_name(),
                 where.line());
    std::abort();
  }
}

void require(bool condition, std::source_location where) {
  observe(condition, where);
}

void observe_result(int actual, int expected, std::source_location where) {
  observe(actual == expected, where);
}

void observe_count(std::size_t actual, std::size_t expected,
                   std::source_location where) {
  observe(actual == expected, where);
}
} // namespace sched_flow_test::hosted

int main() {
  using namespace sched_flow_test::hosted;
  inline_completes_in_start();
  manual_limits_and_clock();
  manual_closes_and_reports_overflow();
  manual_limits_reentrant_work_and_drains_accepted_timers();
  loop_finishes_before_run_and_drains_reentrant_work();
  loop_wakes_and_publishes_multiple_producers();
  loop_stopped_receiver_can_destroy_state();
  static_scheduler_receiver_can_destroy_state();
}
