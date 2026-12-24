#include <boost/ut.hpp>

#include "overlap.hpp"

#include <array>

int main() {
  using namespace boost::ut;

  "overlap bounds and requested depth"_test = [] {
    const std::array<perf_overlap::interval, 4> intervals{{
        {1, 5},
        {2, 4},
        {4, 8},
        {9, 8},
    }};
    expect(perf_overlap::lower_bound(intervals) == 2);

    const std::array<perf_overlap::interval, 2> touching{{{1, 2}, {2, 3}}};
    expect(perf_overlap::lower_bound(touching) == 1);

    const std::array<perf_overlap::interval, 1> complete_before_return{
        {{3, 2}}};
    expect(perf_overlap::lower_bound(complete_before_return) == 0);

    expect(!(!perf_overlap::requested_depth_proven(1, 1, 0) ||
             perf_overlap::requested_depth_proven(3, 4, 3) ||
             perf_overlap::requested_depth_proven(8, 4, 3) ||
             !perf_overlap::requested_depth_proven(8, 4, 4)));
  };

  return cfg<override>.run();
}
