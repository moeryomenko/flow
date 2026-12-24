#include <flow_bench/engines.hpp>

#include <algorithm>
#include <iterator>
#include <limits>

namespace flow::bench {
namespace detail {

case_result read_nanobench(std::string id, std::string unit,
                           std::uint64_t batch,
                           ankerl::nanobench::Result const &result) {
  using measure = ankerl::nanobench::Result::Measure;

  case_result out{.id = std::move(id),
                  .engine = "nanobench",
                  .unit = std::move(unit),
                  .batch = static_cast<double>(batch)};

  for (std::size_t i = 0; i < result.size(); ++i) {
    sample row;

    auto divisor = static_cast<double>(batch);
    row.wall_seconds_per_operation = result.get(i, measure::elapsed) / divisor;

    auto operations =
        static_cast<long double>(result.get(i, measure::iterations)) * batch;
    if (operations > std::numeric_limits<std::uint64_t>::max())
      throw std::overflow_error("nanobench operation count overflow");

    row.operations = static_cast<std::uint64_t>(operations);
    row.repetition = static_cast<std::int64_t>(i);
    row.wall_scope = "calling thread elapsed time";
    row.cpu_scope = "unavailable";
    row.cpu_unavailable_reason = "nanobench does not report process CPU time";
    row.counter_scope = "calling thread";

    if (result.has(measure::cpucycles))
      row.cycles_per_operation = result.get(i, measure::cpucycles) / divisor;

    if (result.has(measure::instructions))
      row.instructions_per_operation =
          result.get(i, measure::instructions) / divisor;

    if (result.has(measure::branchmisses))
      row.branch_misses_per_operation =
          result.get(i, measure::branchmisses) / divisor;

    if (result.has(measure::branchinstructions))
      row.branch_instructions_per_operation =
          result.get(i, measure::branchinstructions) / divisor;

    if (result.has(measure::contextswitches))
      row.context_switches_per_operation =
          result.get(i, measure::contextswitches) / divisor;

    if (result.has(measure::pagefaults))
      row.page_faults_per_operation =
          result.get(i, measure::pagefaults) / divisor;

    if (!row.cycles_per_operation && !row.instructions_per_operation &&
        !row.branch_misses_per_operation)
      row.counter_unavailable_reason =
          "nanobench performance counters unavailable";

    out.samples.push_back(std::move(row));
  }

  out.aggregates.push_back(
      {"median", "seconds/operation",
       result.median(measure::elapsed) / static_cast<double>(batch),
       std::nullopt});
  out.aggregates.push_back({"median_absolute_percent_error", "ratio",
                            result.medianAbsolutePercentError(measure::elapsed),
                            std::nullopt});

  return out;
}

class reporter final : public benchmark::BenchmarkReporter {
public:
  reporter(std::string id, std::string unit, int workers)
      : id_(std::move(id)), unit_(std::move(unit)), workers_(workers) {}
  bool ReportContext(Context const &) override { return true; }
  void ReportRuns(std::vector<Run> const &runs) override {
    for (auto const &run : runs) {
      if (run.skipped || run.iterations <= 0)
        throw std::runtime_error("Google Benchmark failed: " +
                                 run.skip_message);

      auto found = std::find_if(results.begin(), results.end(),
                                [&](case_result const &value) {
                                  return value.driver_threads == run.threads;
                                });
      if (found == results.end()) {
        case_result value;

        value.id = id_;
        value.unit = unit_;
        value.engine = "google-benchmark";
        value.driver_threads = static_cast<int>(run.threads);
        value.flow_workers = workers_;
        results.push_back(std::move(value));
        found = std::prev(results.end());
      }

      auto count = static_cast<double>(run.iterations);
      if (run.run_type == Run::RT_Aggregate) {
        found->aggregates.push_back(
            {run.aggregate_name,
             run.aggregate_unit == benchmark::kPercentage ? "ratio"
                                                          : "seconds/operation",
             run.aggregate_unit == benchmark::kPercentage
                 ? run.real_accumulated_time
                 : run.real_accumulated_time / count,
             run.threads == 1
                 ? std::optional<double>{run.aggregate_unit ==
                                                 benchmark::kPercentage
                                             ? run.cpu_accumulated_time
                                             : run.cpu_accumulated_time / count}
                 : std::nullopt});
      } else {
        sample row;

        row.wall_seconds_per_operation = run.real_accumulated_time / count;
        if (run.threads == 1)
          row.process_cpu_seconds_per_operation =
              run.cpu_accumulated_time / count;

        row.operations = static_cast<std::uint64_t>(run.iterations);
        row.repetition = run.repetition_index;
        row.wall_scope = "mean driver elapsed time";
        row.cpu_scope = run.threads == 1 ? "process" : "unavailable";

        if (run.threads != 1)
          row.cpu_unavailable_reason =
              "process CPU time is not measured with multiple drivers";

        row.counter_scope = "unavailable";
        row.counter_unavailable_reason =
            "Google Benchmark hardware counters not requested";

        found->samples.push_back(std::move(row));
      }
    }
  }

  std::vector<case_result> results;

private:
  std::string id_;
  std::string unit_;
  int workers_;
};

std::vector<case_result> run_google(
    std::string const &id, std::string const &unit, google_config const &config,
    void (*register_case)(void *, std::string const &, google_registration),
    void *callable) {
  benchmark::ClearRegisteredBenchmarks();

  for (int count : config.threads)
    register_case(callable, id,
                  {count, config.repetitions, config.warmup_seconds});

  reporter output(id, unit, config.flow_workers);

  int argc = 1;

  char program[] = "flow-bench";
  char *argv[] = {program, nullptr};
  benchmark::Initialize(&argc, argv);

  try {
    benchmark::RunSpecifiedBenchmarks(&output);

    benchmark::ClearRegisteredBenchmarks();

    benchmark::Shutdown();
  } catch (...) {
    benchmark::ClearRegisteredBenchmarks();

    benchmark::Shutdown();

    throw;
  }

  return std::move(output.results);
}
} // namespace detail

std::vector<case_result> registry::run() {
  std::vector<case_result> results;

  for (auto &item : cases_) {
    auto next = item->run();
    results.insert(results.end(), std::make_move_iterator(next.begin()),
                   std::make_move_iterator(next.end()));
  }

  return results;
}
} // namespace flow::bench
