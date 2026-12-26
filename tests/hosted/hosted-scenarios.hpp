#pragma once

#include <cstddef>
#include <source_location>

namespace flow_test::hosted {

void observe(bool condition,
             std::source_location where = std::source_location::current());

void require(bool condition,
             std::source_location where = std::source_location::current());

void observe_result(
    int actual, int expected,
    std::source_location where = std::source_location::current());

void observe_count(
    std::size_t actual, std::size_t expected,
    std::source_location where = std::source_location::current());

void mutex_contenders_all_make_progress();

void inline_completes_in_start();

void manual_limits_and_clock();

void manual_closes_and_reports_overflow();

void manual_limits_reentrant_work_and_drains_accepted_timers();

void loop_finishes_before_run_and_drains_reentrant_work();

void loop_wakes_and_publishes_multiple_producers();

void loop_stopped_receiver_can_destroy_state();

void static_scheduler_receiver_can_destroy_state();
} // namespace flow_test::hosted
