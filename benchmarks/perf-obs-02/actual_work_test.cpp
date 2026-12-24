#include <boost/ut.hpp>

#include "actual_work.hpp"

#include <cstdint>
#include <sstream>
#include <string>

int main() {
  using namespace boost::ut;

  "actual work receipts reflect verified completions"_test = [] {
    std::ostringstream failed;

    perf_batch::write_actual_work(failed, false, 1, 4, 33);
    expect(failed.str() ==
           "\"actual_segments\":null,\"actual_logical_bytes\":null,"
           "\"actual_segments_basis\":\"verified_completions_"
           "x_configured_geometry\"");

    std::ostringstream verified;

    perf_batch::write_actual_work(verified, true, 3, 5, 33);
    expect(verified.str() ==
           "\"actual_segments\":15,\"actual_logical_bytes\":792,"
           "\"actual_segments_basis\":\"verified_completions_"
           "x_configured_geometry\"");
  };

  return cfg<override>.run();
}
