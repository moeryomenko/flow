#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace flow::bench {

enum class goal : std::uint8_t { unspecified, lower, higher };
enum class observation_kind : std::uint8_t {
  process,
  epoch,
  engine_repeat,
  aggregate
};

enum class measurement_origin : std::uint8_t {
  direct,
  latency_samples,
  compatible_histogram
};

struct geometry {
  std::uint64_t batch{}, driver_threads{}, flow_workers{}, workload_size{},
      seed{};
  bool operator==(const geometry &) const = default;
};

struct histogram {
  std::vector<double> upper_bounds;
  std::vector<std::uint64_t> counts;
};

struct series {
  std::string unit, environment;
  goal direction{goal::unspecified};
  std::vector<double> samples;
  // Each sample is a process repetition. Paired comparisons require one
  // unique block identifier per sample in both series.
  std::vector<std::string> blocks;
  std::vector<std::string> block_orders;
  std::vector<std::string> process_ids;
  std::map<std::string, std::string> compatibility;
  std::string case_id, metric_id;
  geometry shape;
  observation_kind kind{observation_kind::process};
  measurement_origin origin{measurement_origin::direct};
  std::vector<std::uint64_t> populations;
  std::vector<std::vector<double>> latency_observations;
  std::vector<histogram> histograms;
  // Counter scope describes the observed process, driver, worker or system.
  std::string counter_scope;
  std::string unavailable_reason;
  std::optional<std::uint64_t> lost_samples;
  std::string loss_reason;
};

using dataset = std::map<std::string, series>;
std::string stable_key(const series &);
struct optional_value {
  std::optional<std::string> value;
  std::string reason;
};

struct profile_reference {
  std::string tool, path, status, reason;
  std::string run_id, case_id, build_id;
  std::uint64_t seed{};
  std::map<std::string, optional_value> metadata;
};

struct run {
  unsigned schema_version{1};
  std::map<std::string, optional_value> metadata;
  dataset measurements;
  std::vector<profile_reference> profiles;
};

struct row {
  std::string name, status;
  series base{}, current{};
  double delta{}, low{}, high{};
  bool measured{};
  std::string reason;
};

enum class bootstrap : std::uint8_t { independent, paired };
enum class report_view : std::uint8_t { comparison, run };
struct comparison_options {
  bootstrap method{bootstrap::independent};
  std::uint32_t seed{42};
  double threshold_pct{5};
  unsigned rounds{2000};
  unsigned minimum_repetitions{10};
};

struct report {
  std::vector<row> rows;
  int exit_code{};
  comparison_options options{};
  std::string error;
  std::vector<profile_reference> profiles;
  bool detailed{};
  report_view view{report_view::comparison};
};

enum class format : std::uint8_t { terminal, markdown, json, html };
std::expected<dataset, std::string> read(std::istream &);
std::expected<run, std::string> read_json(std::istream &);
std::expected<std::string, std::string> write_json(const run &);
std::expected<void, std::string> save_baseline(const std::filesystem::path &,
                                               const run &);
report compare(const dataset &, const dataset &);
report compare(const dataset &, const dataset &, const comparison_options &);
report compare(const run &, const run &, const comparison_options & = {});
report summarize(const run &);
std::string render(const report &, format);
} // namespace flow::bench
