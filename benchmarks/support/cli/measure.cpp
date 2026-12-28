#include "measure.hpp"
#include "cpu-cases.hpp"

#include "build_context.hpp"

#include <flow/detail/native-wait.hpp>
#include <flow/ext/queue.hpp>
#include <flow/hosted.hpp>
#include <flow/memory/resource.hpp>
#include <flow_bench/engines.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <link.h>
#include <numeric>
#include <sched.h>
#include <stdexcept>
#include <sys/utsname.h>
#include <system_error>
#include <thread>

namespace flow::bench::cli {
namespace {

namespace ex = flow::native_detail;
using namespace std::chrono_literals;

std::string line(const std::filesystem::path &path) {
  std::ifstream input(path);

  std::string result;
  std::getline(input, result);

  return result;
}

std::string cpu_name() {
  std::ifstream cpus("/proc/cpuinfo");
  for (std::string text; std::getline(cpus, text);) {
    if (text.starts_with("model name")) {
      const auto start = text.find_first_not_of(" \t", text.find(':') + 1);
      if (start != std::string::npos) {
        return text.substr(start);
      }
    }
  }

  return {};
}

void note(run &result, std::string key, std::string value,
          std::string reason = "not exposed by this system") {
  auto field = value.empty() ? optional_value{std::nullopt, std::move(reason)}
                             : optional_value{std::move(value), {}};
  result.metadata.emplace(std::move(key), std::move(field));
}

void cpu_context(run &result) {
  cpu_set_t placement;
  CPU_ZERO(&placement);

  std::string affinity;

  std::string topology;

  std::string governors;

  if (sched_getaffinity(0, sizeof(placement), &placement) == 0) {
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
      if (!CPU_ISSET(cpu, &placement)) {
        continue;
      }

      const auto index = std::to_string(cpu);
      const auto sys =
          std::filesystem::path("/sys/devices/system/cpu") / ("cpu" + index);
      const auto siblings = line(sys / "topology/thread_siblings_list");
      const auto governor = line(sys / "cpufreq/scaling_governor");

      affinity += index + ';';
      if (!siblings.empty()) {
        topology += index + '=' + siblings + ';';
      }

      if (!governor.empty()) {
        governors += index + '=' + governor + ';';
      }
    }
  }

  note(result, "cpu", cpu_name());

  note(result, "affinity", std::move(affinity));

  note(result, "topology", std::move(topology));

  note(result, "governor", std::move(governors));

  note(result, "smt", line("/sys/devices/system/cpu/smt/active"));
}

std::string library_identity() {
  const char *selected = nullptr;

  dl_iterate_phdr(
      [](dl_phdr_info *module, std::size_t, void *output) {
        const std::string_view path(module->dlpi_name);

        const auto name = path.substr(path.find_last_of('/') + 1);
        if (name.starts_with("libstdc++.so") || name.starts_with("libc++.so")) {
          *static_cast<const char **>(output) = module->dlpi_name;

          return 1;
        }

        return 0;
      },
      &selected);
  if (selected == nullptr) {
    return {};
  }

  std::error_code error;
  const auto resolved = std::filesystem::canonical(selected, error);

  return error ? std::filesystem::path(selected).filename().string()
               : resolved.filename().string();
}

std::vector<case_result> run_case(std::string_view id, std::uint64_t seed) {
  registry cases;

  if (id == queue_case) {
    struct queue_fixture {
      flow::bounded_queue<std::uint64_t> queue{2};
      ~queue_fixture() { queue.close(); }
    } fixture;

    auto &queue = fixture.queue;

    auto value = seed;

    bool valid = true;
    cases
        .micro(std::string(id),
               [&] {
                 const auto pushed = queue.try_push(value);
                 const auto popped = queue.try_pop();
                 valid &=
                     pushed == flow::queue_status::success && popped == value;
                 consume(popped);

                 ++value;
               })
        .unit("op")
        .epochs(51)
        .warmup(10)
        .verify([&] {
          if (!valid) {
            throw std::runtime_error("queue roundtrip returned incorrect data");
          }
        });

    return cases.run();
  }
  if (id == memory_case) {
    namespace mem = flow::memory;

    mem::scheduler_resource resource;

    constexpr std::size_t size = 128;

    constexpr std::size_t alignment = 64;

    if (!resource.fixed_available()) {
      throw std::system_error(std::make_error_code(std::errc::not_supported),
                              "Flow slab reservation unavailable");
    }

    bool valid = true;
    cases
        .micro(std::string(id),
               [&] {
                 auto *block = resource.try_allocate(size, alignment);
                 if (!block) {
                   valid = false;
                   return;
                 }

                 consume(block);
                 resource.deallocate(block, size, alignment);
               })
        .unit("op")
        .epochs(51)
        .warmup(10)
        .prepare([&] {
          auto *block = resource.try_allocate(size, alignment);
          if (!block) {
            throw std::runtime_error("Flow slab allocation failed");
          }

          const auto origin = resource.origin(block);
          resource.deallocate(block, size, alignment);

          if (origin != mem::allocation_origin::slab) {
            throw std::runtime_error(
                "Flow slab fell back to the system allocator");
          }
        })
        .verify([&] {
          if (!valid) {
            throw std::runtime_error(
                "Flow slab allocation failed during measurement");
          }
        });

    return cases.run();
  }
  if (id == scheduler_case) {
    struct hosted_fixture {
      ex::run_loop loop;
      std::jthread worker{[this] { loop.run(); }};
      ~hosted_fixture() { loop.finish(); }
    } fixture;

    auto scheduler = fixture.loop.get_static_scheduler();

    bool valid = true;
    cases
        .parallel(std::string(id),
                  [&](iteration &iterations) {
                    for (auto step : iterations) {
                      consume(step.worker_index());

                      auto result =
                          flow::wait_detail::sync_wait(ex::schedule(scheduler));
                      valid &= result.has_value();
                      consume(result);
                    }
                  })
        .threads({1})
        .flow_workers(1)
        .repetitions(3)
        .warmup(10ms)
        .verify([&] {
          if (!valid) {
            throw std::runtime_error("scheduled operation did not complete");
          }
        });

    return cases.run();
  }
  if (id == cpu_case || id == ves_case || id == parallel_case) {
    return run_cpu_case(id, seed);
  }
  if (id == file_case || id == tcp_case) {
    return run_io_case(id, seed);
  }

  throw std::runtime_error("unknown case: " + std::string(id));
}

struct counter {
  const char *metric;
  const char *unit;
  std::optional<double> sample::*field;
};

constexpr std::array counters{
    counter{"cycles/op", "cycles/op", &sample::cycles_per_operation},
    counter{"instructions/op", "instructions/op",
            &sample::instructions_per_operation},
    counter{"branch_misses", "misses/op", &sample::branch_misses_per_operation},
    counter{"branch_instructions", "instructions/op",
            &sample::branch_instructions_per_operation},
    counter{"context_switches", "switches/op",
            &sample::context_switches_per_operation},
    counter{"page_faults", "faults/op", &sample::page_faults_per_operation},
};

series metric(const case_result &input, std::uint64_t seed, std::string id,
              std::string unit, goal direction) {
  series result{};

  result.case_id = input.id;
  result.metric_id = std::move(id);
  result.unit = std::move(unit);
  result.direction = direction;
  result.shape = {static_cast<std::uint64_t>(input.batch),
                  static_cast<std::uint64_t>(input.driver_threads),
                  static_cast<std::uint64_t>(input.flow_workers), 1, seed};

  const auto entry = std::ranges::find(workloads, input.id, &workload::id);
  if (entry == workloads.end()) {
    throw std::logic_error("unregistered workload result");
  }

  result.shape.workload_size = entry->size;

  result.kind = input.engine == "nanobench" ? observation_kind::epoch
                                            : observation_kind::engine_repeat;

  result.compatibility.emplace("engine", input.engine);
  if (result.kind == observation_kind::epoch) {
    result.compatibility.emplace("warmup_iterations",
                                 std::to_string(input.warmup_iterations));
  } else {
    result.compatibility.emplace("min_warmup_seconds",
                                 std::format("{}", input.warmup_time.count()));
  }

  result.lost_samples = 0;

  return result;
}

template <typename Get>
void collect(dataset &data, const case_result &input, series values, Get &&get,
             std::string scope, std::string unavailable) {
  values.counter_scope = std::move(scope);

  for (const auto &current : input.samples) {
    const auto value = get(current);
    if (!value) {
      values.unavailable_reason = unavailable.empty()
                                      ? "engine did not report this value"
                                      : std::move(unavailable);

      values.samples.clear();
      values.populations.clear();

      break;
    }

    values.samples.push_back(*value);
    values.populations.push_back(current.operations);
  }

  const auto key = stable_key(values);
  data.emplace(key, std::move(values));
}

} // namespace

run environment(std::string run_id, std::string build_id,
                std::string profiling_mode) {
  run result;
  note(result, "run_id", std::move(run_id));
  note(result, "build_id", std::move(build_id), "ELF GNU build ID unavailable");
  note(result, "revision", std::string(build_context::revision));
  note(result, "dirty", std::string(build_context::dirty));
  note(result, "toolchain", std::string(build_context::compiler));
  note(result, "flags", std::string(build_context::flags));
  note(result, "flow_profile",
       std::string(build_context::execution_profile.empty()
                       ? "native C++23"
                       : build_context::execution_profile));
  note(result, "stl", library_identity(),
       "standard library metadata unavailable");
  note(result, "backend", "nanobench and Google Benchmark");
  note(result, "backend_version", "nanobench 4.3.11 / Google Benchmark 1.9.4");
  note(result, "allocator", "Flow defaults and process system allocator");
  note(result, "workload_hash", std::string(build_context::workload_hash));
  note(result, "profiling_mode", std::move(profiling_mode));
  note(result, "clock", "engine wall clock and process CPU clock");

  utsname host{};
  note(result, "kernel", uname(&host) == 0 ? host.release : "");
  cpu_context(result);

  return result;
}

dataset measure(std::string_view id, std::uint64_t seed) {
  dataset data;

  for (const auto &input : run_case(id, seed)) {
    if (input.samples.empty()) {
      throw std::runtime_error("benchmark engine returned no samples");
    }

    const auto &first = input.samples.front();

    collect(
        data, input, metric(input, seed, "wall", "ns/op", goal::lower),
        [](const sample &s) {
          return std::optional{s.wall_seconds_per_operation * 1e9};
        },
        first.wall_scope, "wall clock unavailable");
    collect(
        data, input, metric(input, seed, "throughput", "ops/s", goal::higher),
        [](const sample &s) -> std::optional<double> {
          if (s.wall_seconds_per_operation <= 0) {
            return std::nullopt;
          }

          return 1.0 / s.wall_seconds_per_operation;
        },
        first.wall_scope, "wall clock did not resolve a positive duration");

    collect(
        data, input, metric(input, seed, "process_cpu", "ns/op", goal::lower),
        [](const sample &s) {
          return s.process_cpu_seconds_per_operation.transform(
              [](double value) { return value * 1e9; });
        },
        first.cpu_scope, first.cpu_unavailable_reason);
    for (const auto &entry : counters) {
      collect(
          data, input,
          metric(input, seed, entry.metric, entry.unit, goal::lower),
          [&entry](const sample &s) { return s.*entry.field; },
          first.counter_scope, first.counter_unavailable_reason);
    }

    collect(
        data, input,
        metric(input, seed, "IPC", "instructions/cycle", goal::higher),
        [](const sample &s) -> std::optional<double> {
          if (!s.cycles_per_operation || *s.cycles_per_operation == 0 ||
              !s.instructions_per_operation) {
            return std::nullopt;
          }

          return *s.instructions_per_operation / *s.cycles_per_operation;
        },
        first.counter_scope,
        "requires positive cycles and an instruction count");
    auto cache = metric(input, seed, "cache_misses", "misses/op", goal::lower);

    cache.unavailable_reason = "engine did not report cache misses";
    cache.counter_scope = "unavailable";

    const auto cache_key = stable_key(cache);

    data.emplace(cache_key, std::move(cache));
    for (const auto &aggregate : input.aggregates) {
      const auto add = [&](std::string prefix, double value,
                           const std::string &scope) {
        const bool ratio = aggregate.unit == "ratio";
        auto row = metric(input, seed, prefix + aggregate.name,
                          ratio ? "ratio" : "ns/op", goal::lower);

        row.counter_scope = scope;
        row.kind = observation_kind::aggregate;
        row.samples = {ratio ? value : value * 1e9};

        const auto key = stable_key(row);
        data.emplace(key, std::move(row));
      };

      add("wall/aggregate/", aggregate.wall_seconds_per_operation,
          first.wall_scope);
      if (aggregate.process_cpu_seconds_per_operation) {
        add("cpu/aggregate/", *aggregate.process_cpu_seconds_per_operation,
            first.cpu_scope);
      }
    }
  }

  return data;
}

void merge_process(dataset &summary, const dataset &measurements,
                   std::string process_id) {
  for (const auto &[key, raw] : measurements) {
    if (raw.kind == observation_kind::aggregate) {
      continue;
    }

    auto [position, inserted] = summary.try_emplace(key, raw);
    auto &series = position->second;

    if (inserted) {
      series.kind = observation_kind::process;
      series.samples.clear();
      series.populations.clear();
      series.process_ids.clear();
    } else if (series.unit != raw.unit ||
               series.compatibility != raw.compatibility) {
      throw std::runtime_error("incompatible measurement process");
    }

    if (raw.samples.empty() || !series.unavailable_reason.empty()) {
      series.unavailable_reason = raw.unavailable_reason.empty()
                                      ? series.unavailable_reason
                                      : raw.unavailable_reason;
      series.samples.clear();
      series.populations.clear();
      series.process_ids.clear();

      continue;
    }

    auto observations = raw.samples;
    std::ranges::sort(observations);
    const auto size = observations.size();
    series.samples.push_back(
        std::midpoint(observations[(size - 1) / 2], observations[size / 2]));
    series.process_ids.push_back(process_id);

    if (raw.populations.size() != raw.samples.size()) {
      throw std::runtime_error("missing operation counts");
    }

    std::uint64_t operations = 0;
    for (auto count : raw.populations) {
      if (!count ||
          count > std::numeric_limits<std::uint64_t>::max() - operations) {
        throw std::runtime_error("invalid operation count");
      }

      operations += count;
    }

    series.populations.push_back(operations);
  }
}

} // namespace flow::bench::cli
