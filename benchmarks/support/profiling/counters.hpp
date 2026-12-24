#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flow::bench::profiling {

// Reads reports from flow-perf-counter. A normalization count must refer to
// the same command and inherited-task scope as the measurements.
[[nodiscard]] std::string
read_counter_capture(const std::filesystem::path &path,
                     std::optional<std::uint64_t> useful_work = std::nullopt);

[[nodiscard]] std::string read_stat_capture(const std::filesystem::path &path);

[[nodiscard]] std::string
record_event_results(const std::vector<std::string> &requested,
                     const std::optional<std::vector<std::string>> &observed,
                     std::string_view diagnostics);

} // namespace flow::bench::profiling
