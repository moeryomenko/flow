#include <flow_bench/engines.hpp>
#include <atomic>
#include <iostream>

int main() {
  try {
    flow::bench::registry registry;

    std::atomic<int> fixture{0};
    registry
        .micro("queue/roundtrip", [&] { flow::bench::consume(fixture.load()); })
        .unit("op")
        .epochs(3);
    registry
        .parallel("scheduler/submit_wait",
                  [&](flow::bench::iteration &it) {
                    for (auto step : it)
                      flow::bench::consume(step.worker_index());
                  })
        .threads({1, 2})
        .repetitions(2);

    auto results = registry.run();
    for (auto const &result : results) {
      for (auto const &sample : result.samples) {
        std::cout << result.id << '\t' << result.engine << '\t'
                  << result.driver_threads << '\t' << result.flow_workers
                  << '\t' << sample.repetition << '\t' << sample.operations
                  << '\t' << sample.wall_seconds_per_operation << '\n';
      }
    }

    return results.size() == 3 ? 0 : 1;
  } catch (...) {
    return 1;
  }
}
