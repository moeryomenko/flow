#include <boost/ut.hpp>

#include "../../src/memory/diagnostic/perf.hpp"

#include <thread>

namespace obs = sched_flow::perf_obs02;
int main() {
  using namespace boost::ut;

  "thread counter overflow is reported"_test = [] {
    expect(fatal(obs::enable()));

    for (std::size_t i = 0; i <= obs::max_threads; ++i) {
      std::thread worker([] { obs::record(obs::event::queue_attempts); });
      worker.join();
    }

    obs::disable();

    const auto recorded = obs::collect();

    expect(recorded.overflow && recorded.size == obs::max_threads);
  };

  return cfg<override>.run();
}
