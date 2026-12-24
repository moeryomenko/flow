#pragma once

#include <flow_bench/engines.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace flow::bench::cli {

inline constexpr std::string_view cpu_case = "cpu/task_submit";
inline constexpr std::string_view ves_case = "ves/affine_f32";
inline constexpr std::string_view parallel_case = "parallel/task_submit";

[[nodiscard]] std::vector<case_result> run_cpu_case(std::string_view id,
                                                    std::uint64_t seed);

} // namespace flow::bench::cli
