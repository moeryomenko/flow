#pragma once

#include "cpu-cases.hpp"
#include "io-cases.hpp"
#include "report.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace flow::bench::cli {

inline constexpr std::string_view queue_case = "queue/roundtrip";
inline constexpr std::string_view scheduler_case = "scheduler/submit_wait";
inline constexpr std::string_view memory_case = "memory/slab_roundtrip";

struct workload {
  std::string_view id;
  std::string_view engine;
  std::uint64_t size;
};

inline constexpr std::array workloads{
    workload{queue_case, "nanobench", 2},
    workload{scheduler_case, "google", 1},
    workload{memory_case, "nanobench", 128},
    workload{cpu_case, "google", 1},
    workload{ves_case, "google", 1024},
    workload{parallel_case, "google", 1},
    workload{file_case, "nanobench", 4096},
    workload{tcp_case, "nanobench", 4096},
};

[[nodiscard]] run environment(std::string run_id, std::string build_id,
                              std::string profiling_mode);
[[nodiscard]] dataset measure(std::string_view id, std::uint64_t seed);

void merge_process(dataset &summary, const dataset &measurements,
                   std::string process_id);

} // namespace flow::bench::cli
