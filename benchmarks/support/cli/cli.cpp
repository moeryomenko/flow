#include "child_process.hpp"
#include "counters.hpp"
#include "measure.hpp"
#include "record.hpp"
#include "report.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace bench = flow::bench;
namespace cli = flow::bench::cli;
namespace profile = flow::bench::profiling;
using namespace std::chrono_literals;
using clock = std::chrono::steady_clock;

struct options {
  std::map<std::string, std::string> values;
  std::vector<fs::path> profiles;

  [[nodiscard]] std::string get(const std::string &flag,
                                const std::string &fallback = {}) const {
    const auto value = values.find(flag);

    return value == values.end() ? fallback : value->second;
  }

  [[nodiscard]] std::string require(const std::string &flag) const {
    auto value = get(flag);
    if (value.empty()) {
      throw std::runtime_error("missing " + flag);
    }

    return value;
  }
};

options parse(std::span<char *> arguments,
              std::initializer_list<std::string_view> allowed) {
  options result;

  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const std::string_view flag = arguments[index];
    if (std::find(allowed.begin(), allowed.end(), flag) == allowed.end()) {
      throw std::runtime_error("unknown option: " + std::string(flag));
    }
    if (index + 1 == arguments.size() ||
        std::string_view(arguments[index + 1]).starts_with("--")) {
      throw std::runtime_error("missing value for " + std::string(flag));
    }
    if (flag == "--profiles") {
      do {
        result.profiles.emplace_back(arguments[++index]);
      } while (index + 1 < arguments.size() &&
               !std::string_view(arguments[index + 1]).starts_with("--"));

      continue;
    }
    if (!result.values.emplace(flag, arguments[++index]).second) {
      throw std::runtime_error("duplicate option: " + std::string(flag));
    }
  }

  return result;
}

std::uint64_t number(std::string_view input) {
  std::uint64_t result{};

  const auto parsed =
      std::from_chars(input.data(), input.data() + input.size(), result);
  if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size()) {
    throw std::runtime_error("expected an unsigned integer: " +
                             std::string(input));
  }

  return result;
}

bench::comparison_options comparison_policy(const options &args) {
  bench::comparison_options policy;

  if (args.values.contains("--threshold")) {
    const auto text = args.require("--threshold");

    const auto converted = std::from_chars(
        text.data(), text.data() + text.size(), policy.threshold_pct);
    if (converted.ec != std::errc{} ||
        converted.ptr != text.data() + text.size() ||
        !std::isfinite(policy.threshold_pct) || policy.threshold_pct <= 0 ||
        policy.threshold_pct >= 100) {
      throw std::runtime_error("--threshold must be a percentage in (0, 100)");
    }
  }

  const auto method = args.get("--method", "independent");
  if (method == "paired") {
    policy.method = bench::bootstrap::paired;
  } else if (method != "independent") {
    throw std::runtime_error("unknown bootstrap method: " + method);
  }

  const auto seed = number(args.get("--seed", "42"));

  if (seed > UINT32_MAX) {
    throw std::runtime_error("comparison seed exceeds 32 bits");
  }
  policy.seed = static_cast<std::uint32_t>(seed);

  return policy;
}

void new_directory(const fs::path &directory) {
  if (!fs::create_directories(directory)) {
    throw std::runtime_error("directory already exists: " + directory.string());
  }
}

fs::path run_file(const fs::path &location) {
  return fs::is_directory(location) ? location / "run.json" : location;
}

bench::run read_run(const fs::path &location) {
  const auto file = run_file(location);

  std::ifstream input(file, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + file.string());
  }

  const auto result = bench::read_json(input);
  if (!result) {
    throw std::runtime_error(file.string() + ": " + result.error());
  }

  return *result;
}

void write_text(const fs::path &file, std::string_view text) {
  std::ofstream output(file, std::ios::binary);
  output << text;

  output.close();
  if (!output) {
    throw std::runtime_error("cannot write " + file.string());
  }
}

void save_run(const fs::path &file, const bench::run &data) {
  if (const auto result = bench::save_baseline(file, data); !result) {
    throw std::runtime_error(result.error());
  }
}

std::string run_id() {
  return std::to_string(
             std::chrono::system_clock::now().time_since_epoch().count()) +
         '-' + std::to_string(getpid());
}

bool never_interrupted() noexcept { return false; }

std::string elf_build_id(const fs::path &executable, const fs::path &output) {
  const std::vector<std::string> command{"readelf", "-n", executable.string()};

  const auto notes = output / "build-id.stdout";

  auto process = profile::child_process::launch(command, notes,
                                                output / "build-id.stderr");
  if (!process) {
    return {};
  }

  const auto code = process->wait_until(clock::now() + 5s, never_interrupted);
  if (!code || !code->success()) {
    return {};
  }

  std::ifstream input(notes);

  constexpr std::string_view label = "Build ID: ";
  for (std::string line; std::getline(input, line);) {
    const auto position = line.find(label);
    if (position != std::string::npos) {
      return line.substr(position + label.size());
    }
  }

  return {};
}

void writer(const bench::report &result, const fs::path &output) {
  write_text(output / "report.terminal",
             bench::render(result, bench::format::terminal));

  write_text(output / "report.md",
             bench::render(result, bench::format::markdown));

  write_text(output / "report.json",
             bench::render(result, bench::format::json));

  write_text(output / "report.html",
             bench::render(result, bench::format::html));

  std::cout << bench::render(result, bench::format::terminal);
}

bool known_case(std::string_view id) {
  return std::ranges::find(cli::workloads, id, &cli::workload::id) !=
         cli::workloads.end();
}

void measure_child(const options &args, const fs::path &exe) {
  const auto output = fs::path(args.require("--out"));
  new_directory(output);
  auto run =
      cli::environment(args.require("--run-id"), elf_build_id(exe, output),
                       args.get("--profile-mode", "none"));
  const auto scenario = args.require("--case");
  const auto seed = number(args.require("--seed"));

  try {
    if (!known_case(scenario)) {
      throw std::runtime_error("unknown case: " + scenario);
    }

    run.measurements = cli::measure(scenario, seed);

    run.metadata.emplace("status", bench::optional_value{"ok", {}});
  } catch (const std::exception &error) {
    bench::series unavailable;

    unavailable.case_id = scenario;
    unavailable.metric_id = "wall";
    unavailable.unit = "ns/op";
    unavailable.direction = bench::goal::lower;
    unavailable.shape.seed = seed;
    unavailable.lost_samples = 0;
    unavailable.unavailable_reason = error.what();

    run.measurements.emplace(bench::stable_key(unavailable),
                             std::move(unavailable));

    const auto *system = dynamic_cast<const std::system_error *>(&error);
    if (!system || system->code() != std::errc::not_supported ||
        args.values.contains("--profile-mode")) {
      run.metadata.emplace("status", bench::optional_value{"error", {}});

      save_run(output / "error.json", run);

      throw;
    }

    run.metadata.emplace("status", bench::optional_value{"unavailable", {}});
  }

  run.metadata.emplace("workload_pid",
                       bench::optional_value{std::to_string(getpid()), {}});

  save_run(output / "run.json", run);
}

void execute_suite(const options &args, const fs::path &exe) {
  const auto suite = args.get("--suite", "smoke");
  if (suite != "smoke" && suite != "core") {
    throw std::runtime_error("unknown benchmark suite");
  }

  std::vector<std::string> selected;

  for (const auto &entry : cli::workloads) {
    if (suite == "core" || entry.id == cli::queue_case ||
        entry.id == cli::scheduler_case) {
      selected.emplace_back(entry.id);
    }
  }

  if (args.values.contains("--case")) {
    const auto id = args.require("--case");
    if (!known_case(id)) {
      throw std::runtime_error("unknown case: " + id);
    }

    selected = {id};
  }

  const auto seed = std::to_string(number(args.get("--seed", "42")));

  const auto repetitions = number(args.get("--processes", "10"));
  if (repetitions == 0 || repetitions > 100) {
    throw std::runtime_error("--processes must be in [1, 100]");
  }

  const auto output = fs::absolute(args.require("--out"));
  new_directory(output);

  const auto id = run_id();
  auto run = cli::environment(id, elf_build_id(exe, output), "none");

  bool partial = false;

  for (std::size_t scenario = 0; scenario < selected.size(); ++scenario) {
    for (std::uint64_t repeat = 0; repeat < repetitions; ++repeat) {
      const auto leaf = "case-" + std::to_string(scenario) + "-process-" +
                        std::to_string(repeat);
      const auto child_output = output / leaf;
      const std::vector<std::string> command{
          exe.string(), "measure-child",
          "--case",     selected[scenario],
          "--out",      child_output.string(),
          "--seed",     seed,
          "--run-id",   id};

      const auto stderr_file = output / (leaf + ".stderr");

      auto child = profile::child_process::launch(
          command, output / (leaf + ".stdout"), stderr_file);
      if (!child) {
        throw std::runtime_error(child.error());
      }

      const auto result =
          child->wait_until(clock::now() + 60s, never_interrupted);
      if (!result || !result->success()) {
        throw std::runtime_error("measurement process failed: " +
                                 stderr_file.string());
      }

      const auto raw = read_run(child_output);

      if (raw.measurements.empty() ||
          !std::ranges::all_of(raw.measurements, [&](const auto &entry) {
            return entry.second.case_id == selected[scenario] &&
                   entry.second.shape.seed == number(seed);
          })) {
        throw std::runtime_error(
            "measurement process returned the wrong case or seed");
      }
      if (raw.measurements.size() == 1 &&
          raw.measurements.begin()->second.samples.empty()) {
        const auto &reason =
            raw.measurements.begin()->second.unavailable_reason;

        if (repeat != 0 || args.values.contains("--case")) {
          throw std::runtime_error(selected[scenario] + ": " + reason);
        }

        std::cerr << selected[scenario] << ": " << reason << "\n";

        partial = true;

        cli::merge_process(run.measurements, raw.measurements, id + "-" + leaf);

        break;
      }

      cli::merge_process(run.measurements, raw.measurements, id + '-' + leaf);
    }
  }

  run.metadata.emplace("status",
                       bench::optional_value{partial ? "partial" : "ok", {}});

  save_run(output / "run.json", run);
  std::cout << output / "run.json" << '\n';
}

void convert_profiles(bench::run &data, const std::vector<fs::path> &profiles,
                      const fs::path &destination) {
  std::size_t next = 0;

  for (const auto &source : profiles) {
    const auto receipt_path =
        fs::is_directory(source) ? source / "capture.json" : source;
    if (fs::file_size(receipt_path) > std::uintmax_t{1024} * 1024) {
      throw std::runtime_error("profile receipt exceeds 1 MiB");
    }

    std::ifstream input(receipt_path, std::ios::binary);

    const auto receipt = nlohmann::json::parse(input);
    if (receipt.at("schema_version") != 1 ||
        receipt.at("status") != "recorded") {
      throw std::runtime_error(
          "profile receipt does not describe a recorded artifact");
    }

    const auto name = fs::path(receipt.at("artifact").get<std::string>());
    if (name.empty() || name.filename() != name || name == ".." ||
        name == ".") {
      throw std::runtime_error("unsafe profile artifact name");
    }

    const auto leaf = fs::path("profiles") / std::to_string(next++) / name;

    bench::profile_reference item{
        .tool = receipt.at("profiler").get<std::string>(),
        .path = leaf.string(),
        .status = "recorded",
        .reason = {},
        .run_id = receipt.at("run_id").get<std::string>(),
        .case_id = receipt.at("case_id").get<std::string>(),
        .build_id = receipt.at("build_id").get<std::string>(),
        .seed = receipt.at("seed").get<std::uint64_t>(),
        .metadata = {}};

    item.metadata.emplace(
        "version", bench::optional_value{
                       receipt.at("profiler_version").get<std::string>(), {}});
    for (const auto *key :
         {"frequency_hz", "pids", "target_pid", "sampled_threads",
          "symbolization", "scheduling", "loss_indicators"}) {
      if (const auto found = receipt.find(key); found != receipt.end()) {
        item.metadata.emplace(key, bench::optional_value{found->dump(), {}});
      }
    }

    const auto &lost = receipt.at("lost_events");

    if (lost.is_number_unsigned()) {
      item.metadata.emplace("lost_events",
                            bench::optional_value{lost.dump(), {}});
    } else if (lost.is_null()) {
      auto reason = receipt.at("loss_reason").get<std::string>();
      if (reason.empty()) {
        throw std::runtime_error(
            "profile loss count is absent without a reason");
      }

      item.metadata.emplace(
          "lost_events",
          bench::optional_value{std::nullopt, std::move(reason)});
    } else {
      throw std::runtime_error("invalid profile loss count");
    }

    data.profiles.push_back(std::move(item));

    if (const auto check = bench::write_json(data); !check) {
      throw std::runtime_error(check.error());
    }

    const auto artifact = receipt_path.parent_path() / name;
    if (!fs::is_regular_file(artifact) || fs::is_symlink(artifact) ||
        fs::file_size(artifact) == 0) {
      throw std::runtime_error("profile artifact is missing or empty");
    }

    fs::create_directories(destination / leaf.parent_path());
    fs::copy_file(artifact, destination / leaf);

    fs::copy_file(receipt_path,
                  destination / leaf.parent_path() / "capture.json");
    if (receipt.value("config", std::string{}) == "perfetto.pbtxt") {
      const auto config = receipt_path.parent_path() / "perfetto.pbtxt";
      if (!fs::is_regular_file(config) || fs::is_symlink(config)) {
        throw std::runtime_error("Perfetto configuration is missing or unsafe");
      }

      fs::copy_file(config,
                    destination / leaf.parent_path() / config.filename());
    }
  }
}

void execute_profile(const options &args, const fs::path &exe) {
  const auto tool = args.require("--tool");
  if (tool != "samply" && tool != "perfetto") {
    throw std::runtime_error("unknown profiler: " + tool);
  }

  const auto scenario = args.require("--case");
  if (!known_case(scenario)) {
    throw std::runtime_error("unknown case: " + scenario);
  }

  const auto directory = fs::absolute(args.require("--out"));
  auto seed = number(args.get("--seed", "42"));

  std::optional<std::string> expected_build;

  auto id = run_id();

  if (const auto baseline = args.get("--input"); !baseline.empty()) {
    const auto source = read_run(baseline);

    const auto source_id = source.metadata.at("run_id").value;
    expected_build = source.metadata.at("build_id").value;

    const auto match =
        std::ranges::find_if(source.measurements, [&scenario](const auto &row) {
          return row.second.case_id == scenario;
        });
    if (match == source.measurements.end() || !source_id || !expected_build) {
      throw std::runtime_error(
          "profile input lacks the requested case, run ID or build ID");
    }

    id = source_id.value();

    seed = match->second.shape.seed;
    if (const auto check = args.get("--seed");
        !check.empty() && number(check) != seed) {
      throw std::runtime_error("profile seed differs from the original run");
    }
  }

  const auto workload_record = directory / "profiled-run";
  const profile::request request{
      .backend =
          tool == "samply" ? profile::tool::samply : profile::tool::perfetto,
      .executable = args.get("--tool-exe", tool),
      .trace_processor = args.get("--trace-processor", "trace_processor_shell"),
      .output = directory,
      .workload = {exe.string(), "measure-child", "--case", scenario, "--out",
                   workload_record.string(), "--run-id", id, "--seed",
                   std::to_string(seed), "--profile-mode", tool},
      .run_id = id,
      .case_id = scenario,
      .seed = seed,
      .workload_build_id = expected_build,
      .ftrace_instance = args.get("--ftrace-instance"),
      .validate_workload = [&]() -> std::expected<pid_t, std::string> {
        try {
          const auto measured = read_run(workload_record);

          if (measured.metadata.at("run_id").value != id ||
              measured.metadata.at("profiling_mode").value != tool ||
              (expected_build &&
               measured.metadata.at("build_id").value != expected_build) ||
              measured.measurements.empty() ||
              !std::ranges::all_of(measured.measurements, [&](const auto &row) {
                return row.second.case_id == scenario &&
                       row.second.shape.seed == seed;
              })) {
            return std::unexpected(
                "profiled workload run, build, mode, case or seed differs");
          }

          const auto child =
              number(measured.metadata.at("workload_pid").value.value_or("0"));
          if (child == 0 || child > std::numeric_limits<pid_t>::max()) {
            return std::unexpected(
                "profiled workload record lacks a valid PID");
          }

          return static_cast<pid_t>(child);
        } catch (const std::exception &error) {
          return std::unexpected("validate profiled workload: " +
                                 std::string(error.what()));
        }
      }};

  const auto result = profile::record(request);
  if (!result) {
    throw std::runtime_error(result.error());
  }

  std::cout << result->receipt << '\n';
}
} // namespace

int main(int argc, char **argv) {
  try {
    const auto executable = fs::canonical("/proc/self/exe");

    const std::string_view command = argc > 1 ? argv[1] : "help";
    const auto flags = std::span(argv, static_cast<std::size_t>(argc))
                           .subspan(std::min(argc, 2));

    if (command == "help" || command == "--help") {
      std::cout << "flow-bench list|run|baseline save|compare|report|profile|"
                   "counters|stat-counters|record-events\n";
    } else if (command == "counters") {
      const auto args = parse(flags, {"--input", "--useful-work"});
      const auto work = args.get("--useful-work");

      std::optional<std::uint64_t> useful_work;
      if (!work.empty()) {
        useful_work = number(work);
      }

      std::cout << profile::read_counter_capture(args.require("--input"),
                                                 useful_work);
    } else if (command == "stat-counters") {
      const auto args = parse(flags, {"--input"});
      std::cout << profile::read_stat_capture(args.require("--input"));
    } else if (command == "record-events") {
      const auto args = parse(flags, {"--input"});
      const auto path = fs::path(args.require("--input"));

      std::error_code error;

      const auto size = fs::file_size(path, error);
      if (error || size > std::uintmax_t{1048576}) {
        throw std::runtime_error("missing or oversized event results input");
      }

      std::ifstream input(path, std::ios::binary);
      if (!input) {
        throw std::runtime_error("cannot open event results input");
      }

      const auto source = nlohmann::json::parse(input);
      const auto requested =
          source.at("requested").get<std::vector<std::string>>();

      std::optional<std::vector<std::string>> observed;
      if (!source.at("observed").is_null()) {
        observed = source.at("observed").get<std::vector<std::string>>();
      }

      std::cout << profile::record_event_results(
          requested, observed, source.at("diagnostics").get<std::string>());
    } else if (command == "list" && flags.empty()) {
      for (const auto &entry : cli::workloads) {
        std::cout << entry.id << "\t" << entry.engine << "\n";
      }
    } else if (command == "run") {
      execute_suite(
          parse(flags, {"--suite", "--case", "--out", "--seed", "--processes"}),
          executable);
    } else if (command == "measure-child") {
      measure_child(parse(flags, {"--case", "--out", "--seed", "--run-id",
                                  "--profile-mode"}),
                    executable);
    } else if (command == "baseline" && !flags.empty() &&
               std::string_view(flags.front()) == "save") {
      const auto args = parse(flags.subspan(1), {"--input", "--out"});

      const auto output = fs::path(args.require("--out"));
      if (output.has_parent_path()) {
        fs::create_directories(output.parent_path());
      }

      save_run(output, read_run(args.require("--input")));
    } else if (command == "compare") {
      const auto args = parse(flags, {"--baseline", "--input", "--out",
                                      "--threshold", "--method", "--seed"});
      const auto result = bench::compare(read_run(args.require("--baseline")),
                                         read_run(args.require("--input")),
                                         comparison_policy(args));
      const auto output = fs::path(args.require("--out"));
      new_directory(output);
      writer(result, output);

      return result.exit_code;
    } else if (command == "report") {
      const auto args = parse(flags, {"--input", "--profiles", "--out"});
      auto data = read_run(args.require("--input"));
      const auto output = fs::path(args.require("--out"));
      new_directory(output);
      convert_profiles(data, args.profiles, output);
      save_run(output / "run.json", data);
      writer(bench::summarize(data), output);
    } else if (command == "profile") {
      execute_profile(parse(flags, {"--tool", "--case", "--out", "--tool-exe",
                                    "--trace-processor", "--input", "--seed",
                                    "--ftrace-instance"}),
                      executable);
    } else {
      throw std::runtime_error("unknown command: " + std::string(command));
    }

    return 0;
  } catch (const std::exception &failure) {
    std::cerr << "flow-bench: " << failure.what() << '\n';

    return 2;
  }
}
