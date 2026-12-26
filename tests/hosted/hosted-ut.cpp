#include <boost/ut.hpp>

#include "hosted-scenarios.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>

namespace flow_test::hosted {

void observe(bool condition, std::source_location where) {
  boost::ut::expect(condition, where);
}

void require(bool condition, std::source_location where) {
  boost::ut::expect(condition, where) << boost::ut::fatal;
}

void observe_result(int actual, int expected, std::source_location where) {
  boost::ut::expect(boost::ut::eq(actual, expected), where);
}

void observe_count(std::size_t actual, std::size_t expected,
                   std::source_location where) {
  boost::ut::expect(boost::ut::eq(actual, expected), where);
}
} // namespace flow_test::hosted

int main() try {
  using namespace boost::ut;
  using namespace flow_test::hosted;

  "hosted mutex releases all contenders"_test =
      mutex_contenders_all_make_progress;
  "inline completes in start"_test = inline_completes_in_start;

  "manual context limits work and controls its clock"_test =
      manual_limits_and_clock;
  "manual context closes and reports timer overflow"_test =
      manual_closes_and_reports_overflow;
  "manual context limits reentrant work and drains timers"_test =
      manual_limits_reentrant_work_and_drains_accepted_timers;
  "run loop drains reentrant work after finishing"_test =
      loop_finishes_before_run_and_drains_reentrant_work;
  "run loop wakes and publishes multiple producers"_test =
      loop_wakes_and_publishes_multiple_producers;
  "stopped receiver can destroy its operation"_test =
      loop_stopped_receiver_can_destroy_state;
  "static scheduler receiver can destroy its operation"_test =
      static_scheduler_receiver_can_destroy_state;
  return cfg<override>.run();
} catch (const std::exception &error) {
  std::cerr << "hosted test failed: " << error.what() << '\n';

  return EXIT_FAILURE;
}
