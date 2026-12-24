#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <sys/types.h>
#include <vector>

namespace flow::bench::profiling {

enum class tool { samply, perfetto };

struct request {
  tool backend;
  std::string executable;
  std::string trace_processor;
  std::filesystem::path output;
  std::vector<std::string> workload;
  std::string run_id;
  std::string case_id;
  std::uint64_t seed;
  unsigned sample_hertz = 1000;
  std::chrono::milliseconds timeout{30000};
  std::optional<std::string> workload_build_id = std::nullopt;
  std::string ftrace_instance{};
  std::function<std::expected<pid_t, std::string>()> validate_workload{};
};

struct capture {
  std::filesystem::path artifact;
  std::filesystem::path receipt;
  std::string version;
  std::optional<std::uint64_t> lost_events;
  std::string loss_reason;
};

// Invoke from the CLI thread. This operation temporarily handles SIGINT and
// creates a fresh artifact directory for the requested unmeasured workload.
[[nodiscard]] std::expected<capture, std::string> record(const request &input);

} // namespace flow::bench::profiling
