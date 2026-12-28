#include "child_process.hpp"
#include "report.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numeric>
#include <nlohmann/json.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace bench = flow::bench;
namespace profile = flow::bench::profiling;
using namespace std::chrono_literals;

bool never_interrupted() noexcept { return false; }

std::string bytes(const fs::path &file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + file.string());
  }

  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

struct fixture {
  std::string executable;
  fs::path directory;
  unsigned commands{};

  fixture(std::string exe, const char *name)
      : executable(std::move(exe)),
        directory(fs::current_path() /
                  ("cli-test-" + std::to_string(getpid()) + "-" + name)) {
    if (!fs::create_directory(directory)) {
      throw std::runtime_error("test directory already exists");
    }
  }

  ~fixture() {
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }

  int invoke(std::vector<std::string> arguments,
             std::string_view program = {}) {
    arguments.insert(arguments.begin(),
                     program.empty() ? executable : std::string{program});
    const auto prefix = std::to_string(++commands);
    auto child =
        profile::child_process::launch(arguments, directory / (prefix + ".out"),
                                       directory / (prefix + ".err"));
    if (!child) {
      throw std::runtime_error(child.error());
    }

    const auto status = child->wait_until(
        std::chrono::steady_clock::now() + 10s, never_interrupted);
    if (!status || status->signal != 0) {
      throw std::runtime_error(status ? "CLI terminated by signal"
                                      : status.error());
    }

    return status->exit_code;
  }
};

bench::run readings(std::string id, double value) {
  bench::run result;

  for (auto key : {"run_id", "build_id", "revision", "dirty", "toolchain",
                   "stl", "flags", "flow_profile", "backend", "backend_version",
                   "cpu", "topology", "smt", "affinity", "governor", "kernel",
                   "allocator", "workload_hash", "clock"}) {
    result.metadata.emplace(key, bench::optional_value{"fixture", {}});
  }
  result.metadata.at("run_id").value = id;
  result.metadata.emplace("profiling_mode", bench::optional_value{"none", {}});
  bench::series values{};
  values.case_id = "fixture/queue";
  values.metric_id = "wall";
  values.unit = "ns/op";
  values.direction = bench::goal::lower;
  values.kind = bench::observation_kind::process;
  values.shape = {1, 1, 1, 1, 42};
  values.lost_samples = 0;

  for (int repeat = 0; repeat < 10; ++repeat) {
    values.samples.push_back(value);
    values.process_ids.push_back(id + '-' + std::to_string(repeat));
  }

  const auto key = bench::stable_key(values);
  result.measurements.emplace(key, std::move(values));

  return result;
}

} // namespace

int main(int argc, char **argv) {
  if (argc > 1 && std::string_view(argv[1]) == "--version") {
    std::cout << "samply test child\n" << std::flush;
    std::_Exit(EXIT_SUCCESS);
  }

  if (argc > 2 && std::string_view(argv[1]) == "record") {
    const auto flags =
        std::span(argv, static_cast<std::size_t>(argc)).subspan(2);
    if (std::string_view(flags.front()) == "--help") {
      std::cout << "--save-only --rate --output\n" << std::flush;
      std::_Exit(EXIT_SUCCESS);
    }

    const auto output = std::ranges::find_if(flags, [](const char *flag) {
      return std::string_view(flag) == "--output";
    });
    if (output == flags.end() || output + 1 == flags.end()) {
      return 2;
    }

    std::ofstream(*(output + 1))
        << R"({"meta":{},"threads":[{"processName":"flow-bench","pid":"4","tid":"4","samples":{"length":1}}]})";
    std::_Exit(EXIT_SUCCESS);
  }

  if (argc != 4) {
    return 2;
  }
  using namespace boost::ut;
  const std::string executable = argv[1];
  const std::string reporter = argv[2];
  const fs::path examples = argv[3];
  const auto self = fs::absolute(argv[0]).string();

  "stat counter CLI reports decimal estimates"_test = [executable] {
    fixture test(executable, "stat-counters");
    const auto input = test.directory / "stat.csv";
    std::ofstream(input) << "240;;cycles;40;40.00\n";
    const std::vector<std::string> arguments{"stat-counters", "--input",
                                             input.string()};
    expect(fatal(eq(test.invoke(arguments), 0)));

    const auto result = nlohmann::json::parse(
        bytes(test.directory / (std::to_string(test.commands) + ".out")));
    expect(result.at("counters").at(0).at("scaled_estimate_decimal") == "6E+2");
  };

  "record event CLI classifies retained and failed events"_test = [executable] {
    fixture test(executable, "record-events");
    const auto input = test.directory / "events.json";
    const nlohmann::json source = {
        {"requested", {"ibs_op//u", "cycles"}},
        {"observed", {"cycles:u"}},
        {"diagnostics", "ibs_op//u in per-thread mode"}};
    std::ofstream(input) << source.dump();
    const std::vector<std::string> arguments{"record-events", "--input",
                                             input.string()};
    const auto status = test.invoke(arguments);

    expect(fatal(eq(status, 0)));

    const auto result = nlohmann::json::parse(
        bytes(test.directory / (std::to_string(test.commands) + ".out")));
    expect(result.at(0).at("reason") == "unsupported-event-scope");
    expect(result.at(1).at("status") == "available");
  };

  "profile refuses a trace without the measured workload record"_test =
      [executable, self] {
        fixture test(executable, "profile-link");
        const auto output = test.directory / "capture";
        expect(eq(test.invoke({"profile", "--tool", "samply", "--tool-exe",
                               self, "--case", "scheduler/submit_wait", "--out",
                               output.string()}),
                  2));
        expect(bytes(output / "capture.json")
                   .find("validate profiled workload:") != std::string::npos);
        expect(!fs::exists(output / "samply.json"));
      };
  "reporter comparison formats"_test = [reporter, examples] {
    fixture test(reporter, "golden");

    for (const auto *format : {"terminal", "md", "json", "html"}) {
      expect(eq(test.invoke({(examples / "base.tsv").string(),
                             (examples / "current.tsv").string(), format}),
                0));
      const auto actual =
          test.directory / (std::to_string(test.commands) + ".out");
      expect(eq(bytes(actual),
                bytes(examples / (std::string("report.") + format))))
          << format;
    }
  };

  "CLI lists the nanobench and Google cases"_test = [executable] {
    fixture test(executable, "list");
    expect(eq(test.invoke({"list"}), 0));
    std::ifstream input(test.directory / "1.out");
    std::string line;
    std::getline(input, line);
    expect(eq(line, std::string("queue/roundtrip\tnanobench")));
    std::getline(input, line);
    expect(eq(line, std::string("scheduler/submit_wait\tgoogle")));
    std::getline(input, line);
    expect(eq(line, std::string("memory/slab_roundtrip\tnanobench")));

    for (const auto *name :
         {"cpu/task_submit", "ves/affine_f32", "parallel/task_submit"}) {
      std::getline(input, line);
      expect(eq(line, std::string(name) + "\tgoogle"));
    }
  };

  "process repetitions retain raw samples and geometry"_test = [executable] {
    fixture test(executable, "measure");
    const auto output = test.directory / "run";
    const std::vector<std::string> arguments{
        "run",         "--case", "queue/roundtrip", "--seed",       "7",
        "--processes", "2",      "--out",           output.string()};
    expect(fatal(eq(test.invoke(arguments), 0)));
    std::ifstream input(output / "run.json");
    const auto run = bench::read_json(input);

    expect(fatal(run.has_value()));

    const auto wall =
        std::ranges::find_if(run->measurements, [](const auto &row) {
          return row.second.metric_id == "wall";
        });
    expect(fatal(wall != run->measurements.end()));

    const auto &series = wall->second;
    expect(series.kind == bench::observation_kind::process);
    expect(run->metadata.at("status").value == "ok");
    expect(eq(series.unit, std::string("ns/op")));
    expect(eq(series.compatibility.at("warmup_iterations"), std::string("10")));
    expect(fatal(eq(series.populations.size(), std::size_t{2})));
    expect(eq(series.shape.seed, std::uint64_t{7}));
    expect(eq(series.shape.workload_size, std::uint64_t{2}));
    expect(eq(series.samples.size(), std::size_t{2}));
    expect(fatal(eq(series.process_ids.size(), std::size_t{2})));
    expect(series.process_ids[0] != series.process_ids[1]);

    for (int repeat = 0; repeat != 2; ++repeat) {
      const auto child = output / ("case-0-process-" + std::to_string(repeat));
      std::ifstream raw_input(child / "run.json");
      const auto raw = bench::read_json(raw_input);

      expect(fatal(raw.has_value()));

      const auto &epochs = raw->measurements.at(wall->first);

      expect(epochs.kind == bench::observation_kind::epoch);
      expect(eq(epochs.samples.size(), std::size_t{51}));
      expect(epochs.process_ids.empty());
      expect(raw->metadata.at("revision").value ==
             run->metadata.at("revision").value);
      expect(eq(epochs.populations.size(), epochs.samples.size()));
      expect(eq(series.populations[repeat],
                std::accumulate(epochs.populations.begin(),
                                epochs.populations.end(), std::uint64_t{})));
      const auto encoded = bench::write_json(*raw);
      expect(fatal(encoded.has_value()));
      expect(nlohmann::json::parse(*encoded) ==
             nlohmann::json::parse(bytes(child / "run.json")));
      expect(std::ranges::all_of(epochs.populations,
                                 [](auto count) { return count > 0; }));
    }
    expect(eq(test.invoke(arguments), 2));
    expect(
        eq(test.invoke({"run", "--case", "invalid", "--out", output.string()}),
           2));
    expect(eq(
        test.invoke({"run", "--processes", "0", "--out", output.string()}), 2));
  };

  "failed measurement leaves diagnostics without a timing run"_test =
      [executable] {
        fixture test(executable, "failed");
        const auto output = test.directory / "run";
        expect(eq(test.invoke({"measure-child", "--case", "unknown", "--out",
                               output.string(), "--seed", "7", "--run-id",
                               "failure"}),
                  2));
        expect(!fs::exists(output / "run.json"));
        std::ifstream input(output / "error.json");
        const auto failed = bench::read_json(input);
        expect(fatal(failed.has_value()));
        expect(failed->metadata.at("status").value == "error");
        const auto &wall = failed->measurements.begin()->second;
        expect(eq(wall.case_id, std::string("unknown")));
        expect(wall.samples.empty() && !wall.unavailable_reason.empty());
      };

  "CLI lists both I/O cases"_test = [executable] {
    fixture test(executable, "io-list");
    expect(eq(test.invoke({"list"}), 0));

    const auto list = bytes(test.directory / "1.out");

    expect(list.contains("io/file_roundtrip\tnanobench\n"));
    expect(list.contains("tcp/loopback_send\tnanobench\n"));
  };

  "comparison rejects mixed units"_test = [] {
    auto other = readings("current", 0.1);
    other.measurements.begin()->second.unit = "us/op";
    const auto report = bench::compare(readings("base", 100), other);
    expect(eq(report.exit_code, 2));
    expect(fatal(eq(report.rows.size(), std::size_t{1})));
    expect(eq(report.rows.front().status, std::string("INCOMPATIBLE")));
    expect(report.rows.front().reason.contains("unit"));
  };

  "baseline is immutable and slower runs still produce a report"_test =
      [executable] {
        fixture test(executable, "compare");
        const auto initial = (test.directory / "initial.json").string();
        const auto baseline = (test.directory / "baseline.json").string();
        const auto same = (test.directory / "same.json").string();
        const auto slower = (test.directory / "slower.json").string();

        expect(fatal(bench::save_baseline(initial, readings("base", 100.0))
                         .has_value()));
        expect(fatal(
            bench::save_baseline(same, readings("same", 100.0)).has_value()));
        expect(fatal(bench::save_baseline(slower, readings("slower", 120.0))
                         .has_value()));
        expect(eq(test.invoke({"baseline", "save", "--input", initial, "--out",
                               baseline}),
                  0));
        expect(eq(test.invoke({"baseline", "save", "--input", slower, "--out",
                               baseline}),
                  2));
        const auto compared = test.directory / "same-report";
        expect(eq(test.invoke({"compare", "--baseline", baseline, "--input",
                               same, "--out", compared.string()}),
                  0));
        for (const auto *name :
             {"report.terminal", "report.md", "report.json", "report.html"}) {
          expect(fs::is_regular_file(compared / name));
        }

        const auto regression = test.directory / "regression";
        expect(eq(test.invoke({"compare", "--baseline", baseline, "--input",
                               slower, "--out", regression.string()}),
                  0));
        const auto result =
            nlohmann::json::parse(bytes(regression / "report.json"));
        expect(!result.contains("threshold_pct"));
        expect(result.at("rows").at(0).at("status") == "REGRESSED");
        expect(eq(test.invoke({"compare", "--baseline", baseline, "--input",
                               slower, "--threshold", "25", "--out",
                               (test.directory / "custom").string()}),
                  0));
        expect(eq(test.invoke({"compare", "--baseline", baseline, "--input",
                               slower, "--threshold", "invalid", "--out",
                               (test.directory / "bad").string()}),
                  2));
        expect(eq(
            test.invoke({"compare", "--baseline", baseline, "--input", baseline,
                         "--out", (test.directory / "duplicate").string()}),
            2));
      };
  "report reopens a saved run and produces all formats"_test = [executable] {
    fixture test(executable, "report");
    const auto initial = (test.directory / "initial.json").string();
    const auto output = test.directory / "rendered";
    expect(fatal(
        bench::save_baseline(initial, readings("report", 100.0)).has_value()));
    expect(eq(
        test.invoke({"report", "--input", initial, "--out", output.string()}),
        0));
    expect(fs::is_regular_file(output / "report.html"));

    const auto html = bytes(output / "report.html");
    const auto summary = bytes(output / "report.json");

    expect(html.find("MEASUREMENTS") != std::string::npos);
    expect(html.find("<th>Median</th>") != std::string::npos);
    expect(summary.find("\"view\":\"run\"") != std::string::npos);
    expect(summary.find("\"status\":\"MEASURED\"") != std::string::npos);
    std::ifstream saved(output / "run.json");
    expect(bench::read_json(saved).has_value());
  };

  return cfg<override>.run();
}
