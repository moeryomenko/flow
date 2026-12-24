#include <atomic>
#include <boost/ut.hpp>
#include <flow_bench/engines.hpp>
#include <stdexcept>
#include <vector>

int main() {
  try {
    using namespace boost::ut;

    "micro returns raw epochs"_test = [] {
      flow::bench::registry registry;
      int fixture = 3;
      registry.micro("micro", [&] { flow::bench::consume(fixture); })
          .epochs(3)
          .batch(2);
      auto results = registry.run();

      expect(eq(results.size(), std::size_t{1}));
      expect(eq(results[0].samples.size(), std::size_t{3}));
      expect(results[0].samples[0].operations > 0);
      expect(eq(results[0].batch, 2.0));
      expect(eq(results[0].samples[0].operations % 2, std::uint64_t{0}));
      expect(eq(results[0].samples[0].counter_scope,
                std::string{"calling thread"}));
      expect(
          eq(results[0].aggregates[0].unit, std::string{"seconds/operation"}));
      expect(eq(results[0].aggregates[1].unit, std::string{"ratio"}));
    };

    "parallel keeps repetitions and driver counts"_test = [] {
      flow::bench::registry registry;
      std::atomic<int> calls{0};
      int phases = 0;
      registry
          .parallel("parallel",
                    [&](flow::bench::iteration &it) {
                      for (auto step : it) {
                        flow::bench::consume(step.worker_index());
                        ++calls;
                      }
                    })
          .threads({1, 2})
          .repetitions(2)
          .flow_workers(4)
          .prepare([&] { phases = 1; })
          .verify([&] {
            if (calls.load() > 0)
              phases = 2;
          })
          .teardown([&] {
            if (phases == 2)
              phases = 3;
          });
      auto results = registry.run();

      expect(eq(results.size(), std::size_t{2}));
      expect(eq(results[0].samples.size(), std::size_t{2}));
      expect(eq(results[1].samples.size(), std::size_t{2}));
      expect(eq(results[0].driver_threads, 1));
      expect(eq(results[1].driver_threads, 2));
      expect(eq(results[0].flow_workers, 4));
      expect(
          results[0].samples[0].process_cpu_seconds_per_operation.has_value());
      expect(
          !results[1].samples[0].process_cpu_seconds_per_operation.has_value());
      expect(!results[0].aggregates.empty());
      expect(eq(results[0].samples[0].repetition, std::int64_t{0}));
      expect(eq(results[0].samples[1].repetition, std::int64_t{1}));
      expect(calls.load() > 0);
      expect(eq(phases, 3));
    };

    "fixture phases bracket measurement"_test = [] {
      flow::bench::registry registry;
      std::vector<int> phases;
      bool observed = false;
      registry.micro("phases", [&] { observed = true; })
          .epochs(1)
          .prepare([&] { phases.push_back(1); })
          .verify([&] {
            if (observed)
              phases.push_back(2);
          })
          .teardown([&] { phases.push_back(3); });
      auto results = registry.run();

      expect(eq(results.size(), std::size_t{1}));
      expect(eq(phases.size(), std::size_t{3}));
      expect(eq(phases[0], 1));
      expect(eq(phases[1], 2));
      expect(eq(phases[2], 3));
    };

    "teardown runs once after failed verification"_test = [] {
      flow::bench::registry registry;
      int teardowns = 0;
      registry.micro("failure", [] {})
          .epochs(1)
          .verify([] { throw std::runtime_error("invalid result"); })
          .teardown([&] { ++teardowns; });
      bool caught = false;

      try {
        static_cast<void>(registry.run());
      } catch (std::runtime_error const &) {
        caught = true;
      }
      expect(caught);
      expect(eq(teardowns, 1));
    };

    "duplicate case IDs are rejected"_test = [] {
      flow::bench::registry registry;
      registry.micro("duplicate", [] {});
      bool caught = false;

      try {
        registry.micro("duplicate", [] {});
      } catch (std::invalid_argument const &) {
        caught = true;
      }
      expect(caught);
    };

    "duplicate driver counts are rejected"_test = [] {
      flow::bench::registry registry;
      registry.parallel("duplicate threads", [](flow::bench::iteration &) {})
          .threads({1, 1});
      bool caught = false;

      try {
        static_cast<void>(registry.run());
      } catch (std::invalid_argument const &) {
        caught = true;
      }
      expect(caught);
    };
  } catch (...) {
    return 1;
  }
}
