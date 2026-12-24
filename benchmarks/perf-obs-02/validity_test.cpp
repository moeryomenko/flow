#include <boost/ut.hpp>

#include "validity.hpp"

int main() {
  using namespace boost::ut;

  "validity reports the first failed condition"_test = [] {
    expect(perf_validity::reason(true, true, true, true, true).empty());

    expect(!(perf_validity::reason(true, true, false, true, true) !=
             "counter_trace_overflow"));

    expect(!(perf_validity::reason(true, false, true, true, true) !=
             "retry_trace_overflow"));

    expect(!(perf_validity::reason(true, true, true, false, true) !=
             "runtime_phase_incomplete"));

    expect(!(perf_validity::reason(true, true, true, true, false) !=
             "requested_overlap_not_proven"));
  };

  return cfg<override>.run();
}
