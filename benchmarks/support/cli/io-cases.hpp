#pragma once

#include <flow_bench/engines.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace flow::bench::cli {

inline constexpr std::string_view file_case = "io/file_roundtrip";
inline constexpr std::string_view tcp_case = "tcp/loopback_send";

[[nodiscard]] std::vector<case_result> run_io_case(std::string_view id,
                                                   std::uint64_t seed);

} // namespace flow::bench::cli
