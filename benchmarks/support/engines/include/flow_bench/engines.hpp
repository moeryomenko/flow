#pragma once

#include <benchmark/benchmark.h>
#include <nanobench.h>

#include <cstddef>
#include <cstdint>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace flow::bench {

struct sample {
  double wall_seconds_per_operation{};
  std::optional<double> process_cpu_seconds_per_operation;
  std::uint64_t operations{};
  std::optional<double> cycles_per_operation;
  std::optional<double> instructions_per_operation;
  std::optional<double> branch_misses_per_operation;
  std::optional<double> branch_instructions_per_operation;
  std::optional<double> context_switches_per_operation;
  std::optional<double> page_faults_per_operation;
  std::string wall_scope;
  std::string cpu_scope;
  std::string cpu_unavailable_reason;
  std::string counter_scope;
  std::string counter_unavailable_reason;
  std::int64_t repetition{};
};

struct aggregate {
  std::string name;
  std::string unit;
  double wall_seconds_per_operation{};
  std::optional<double> process_cpu_seconds_per_operation;
};

struct case_result {
  std::string id;
  std::string engine;
  std::string unit;
  int driver_threads{1};
  int flow_workers{1};
  double batch{1};
  std::uint64_t warmup_iterations{};
  std::chrono::duration<double> warmup_time{};
  std::vector<sample> samples;
  std::vector<aggregate> aggregates;
};

template <class T> void consume(T &&value) noexcept {
  ankerl::nanobench::doNotOptimizeAway(std::forward<T>(value));
}

class iteration {
public:
  struct step {
    int index;
    [[nodiscard]] int worker_index() const noexcept { return index; }
  };
  class iterator {
  public:
    iterator(benchmark::State::StateIterator value, int index)
        : value_(value), index_(index) {}
    [[nodiscard]] step operator*() const noexcept { return {index_}; }
    iterator &operator++() {
      ++value_;

      return *this;
    }
    bool operator!=(iterator const &other) const {
      return value_ != other.value_;
    }

  private:
    benchmark::State::StateIterator value_;
    int index_;
  };
  explicit iteration(benchmark::State &state) : state_(state) {}
  [[nodiscard]] iterator begin() {
    return {state_.begin(), state_.thread_index()};
  }
  [[nodiscard]] iterator end() { return {state_.end(), state_.thread_index()}; }

private:
  benchmark::State &state_;
};

namespace detail {

struct google_config {
  std::vector<int> threads;
  int repetitions;
  int flow_workers;
  double warmup_seconds;
};

struct google_registration {
  int threads;
  int repetitions;
  double warmup_seconds;
};

case_result read_nanobench(std::string id, std::string unit,
                           std::uint64_t batch,
                           ankerl::nanobench::Result const &result);
std::vector<case_result> run_google(
    std::string const &id, std::string const &unit, google_config const &config,
    void (*register_case)(void *, std::string const &, google_registration),
    void *callable);

struct base_case {
  virtual ~base_case() = default;
  std::function<void()> prepare_fn;
  std::function<void()> verify_fn;
  std::function<void()> teardown_fn;

  std::vector<case_result> run() {
    if (prepare_fn)
      prepare_fn();

    std::vector<case_result> result;

    try {
      result = measure();

      if (verify_fn)
        verify_fn();
    } catch (...) {
      if (teardown_fn)
        teardown_fn();

      throw;
    }

    if (teardown_fn)
      teardown_fn();

    return result;
  }
  virtual std::vector<case_result> measure() = 0;
};

template <class F> struct micro_case final : base_case {
  std::string id;
  std::string unit_name{"op"};
  std::size_t epoch_count{11};
  std::uint64_t warmup_count{0};
  std::uint64_t batch_count{1};
  int worker_count{1};
  F function;
  micro_case(std::string name, F fn)
      : id(std::move(name)), function(std::move(fn)) {}
  micro_case &unit(std::string value) {
    unit_name = std::move(value);

    return *this;
  }
  micro_case &epochs(std::size_t value) {
    epoch_count = value;

    return *this;
  }
  micro_case &warmup(std::uint64_t value) {
    warmup_count = value;

    return *this;
  }
  micro_case &batch(std::uint64_t value) {
    batch_count = value;

    return *this;
  }
  micro_case &flow_workers(int value) {
    worker_count = value;

    return *this;
  }
  template <class G> micro_case &prepare(G &&fn) {
    prepare_fn = std::forward<G>(fn);

    return *this;
  }
  template <class G> micro_case &verify(G &&fn) {
    verify_fn = std::forward<G>(fn);

    return *this;
  }
  template <class G> micro_case &teardown(G &&fn) {
    teardown_fn = std::forward<G>(fn);

    return *this;
  }

  std::vector<case_result> measure() override {
    if (epoch_count == 0 || batch_count == 0 ||
        batch_count > (std::uint64_t{1} << 53U) || worker_count < 1)
      throw std::invalid_argument("invalid micro configuration");

    ankerl::nanobench::Bench bench;
    bench.output(nullptr)
        .unit(unit_name)
        .epochs(epoch_count)
        .warmup(warmup_count)
        .batch(batch_count);
    bench.run(id, function);
    auto result =
        read_nanobench(id, unit_name, batch_count, bench.results().back());
    result.flow_workers = worker_count;
    result.warmup_iterations = warmup_count;

    return {std::move(result)};
  }
};

template <class F> struct parallel_case final : base_case {
  std::string id;
  std::string unit_name{"op"};
  std::vector<int> thread_counts{1};
  int repetition_count{1};
  int worker_count{1};
  std::chrono::duration<double> warmup_time{0};
  F function;
  parallel_case(std::string name, F fn)
      : id(std::move(name)), function(std::move(fn)) {}
  parallel_case &unit(std::string value) {
    unit_name = std::move(value);

    return *this;
  }
  parallel_case &threads(std::vector<int> value) {
    thread_counts = std::move(value);

    return *this;
  }
  parallel_case &repetitions(int value) {
    repetition_count = value;

    return *this;
  }
  parallel_case &flow_workers(int value) {
    worker_count = value;

    return *this;
  }
  parallel_case &warmup(std::chrono::duration<double> value) {
    warmup_time = value;

    return *this;
  }
  template <class G> parallel_case &prepare(G &&fn) {
    prepare_fn = std::forward<G>(fn);

    return *this;
  }
  template <class G> parallel_case &verify(G &&fn) {
    verify_fn = std::forward<G>(fn);

    return *this;
  }
  template <class G> parallel_case &teardown(G &&fn) {
    teardown_fn = std::forward<G>(fn);

    return *this;
  }

  std::vector<case_result> measure() override {
    if (thread_counts.empty() || repetition_count < 1 || worker_count < 1 ||
        !std::isfinite(warmup_time.count()) || warmup_time.count() < 0)
      throw std::invalid_argument("invalid parallel configuration");

    std::set<int> unique_threads;
    for (int count : thread_counts) {
      if (count < 1 || !unique_threads.insert(count).second)
        throw std::invalid_argument("invalid or duplicate driver threads");
    }

    auto results = run_google(
        id, unit_name,
        {thread_counts, repetition_count, worker_count, warmup_time.count()},
        [](void *ptr, std::string const &name, google_registration config) {
          auto &fn = *static_cast<F *>(ptr);
          auto *b = benchmark::RegisterBenchmark(
              name.c_str(), [&fn](benchmark::State &state) {
                iteration it(state);
                fn(it);
              });

          b->Threads(config.threads)
              ->Repetitions(config.repetitions)
              ->UseRealTime();
          if (config.warmup_seconds > 0)
            b->MinWarmUpTime(config.warmup_seconds);

          if (config.threads == 1)
            b->MeasureProcessCPUTime();
        },
        &function);
    for (auto &result : results)
      result.warmup_time = warmup_time;

    return results;
  }
};
} // namespace detail

// Callables are owned by the registry. Referenced fixtures must outlive run().
// Registration and execution are not thread safe; callbacks may run concurrently.
class registry {
public:
  template <class F> auto &micro(std::string id, F &&function) {
    using C = detail::micro_case<std::decay_t<F>>;

    auto item = std::make_unique<C>(std::move(id), std::forward<F>(function));
    auto &ref = *item;
    add(std::move(item), ref.id);

    return ref;
  }
  template <class F> auto &parallel(std::string id, F &&function) {
    using C = detail::parallel_case<std::decay_t<F>>;

    auto item = std::make_unique<C>(std::move(id), std::forward<F>(function));
    auto &ref = *item;
    add(std::move(item), ref.id);

    return ref;
  }

  std::vector<case_result> run();

private:
  void add(std::unique_ptr<detail::base_case> item, std::string const &id) {
    if (id.empty())
      throw std::invalid_argument("empty case ID");

    auto [position, inserted] = names_.insert(id);
    if (!inserted)
      throw std::invalid_argument("duplicate case ID");
    try {
      cases_.push_back(std::move(item));
    } catch (...) {
      names_.erase(position);
      throw;
    }
  }

  std::vector<std::unique_ptr<detail::base_case>> cases_;
  std::set<std::string> names_;
};
} // namespace flow::bench
