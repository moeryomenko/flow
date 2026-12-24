#include "child_process.hpp"
#include "counters.hpp"
#include "record.hpp"

#include <boost/ut.hpp>

#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace profiling = flow::bench::profiling;
using namespace std::chrono_literals;
using clock = std::chrono::steady_clock;

struct fixture {
  fs::path directory;

  explicit fixture(const std::string &name)
      : directory(fs::current_path() /
                  ("profile-test-" + std::to_string(getpid()) + "-" + name)) {
    if (!fs::create_directory(directory)) {
      throw std::runtime_error("test directory already exists");
    }
  }

  ~fixture() {
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }
};

nlohmann::json legacy_counter(nlohmann::json event,
                              std::optional<std::uint64_t> useful_work = {}) {
  const fixture scratch("legacy-counter");
  const auto file = scratch.directory / "capture.json";
  auto capture = nlohmann::json::parse(R"({
    "schema_version":1,"scope":"command-and-inherited-tasks","wall_ns":1,
    "workload_exit":0,"counters":[]
  })");

  event["event"] = "cycles";
  event["unit"] = "count";
  capture["counters"].push_back(event);

  std::ofstream(file) << capture.dump();
  const auto report =
      nlohmann::json::parse(profiling::read_counter_capture(file, useful_work));

  return report.at("counters").at(0);
}

bool never_interrupted() noexcept { return false; }
bool already_interrupted() noexcept { return true; }

std::string read_line(const fs::path &path) {
  std::ifstream input(path);
  std::string line;
  std::getline(input, line);

  return line;
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--version") {
    std::cout << "profiling test fixture 1\n";
    return 0;
  }

  if (argc >= 3 && std::string_view(argv[1]) == "record") {
    if (std::string_view(argv[2]) == "--help") {
      std::cout << "--save-only --rate --output\n";
      return 0;
    }
    for (int index = 2; index + 1 < argc; ++index) {
      if (std::string_view(argv[index]) == "--output") {
        std::ofstream output(argv[index + 1], std::ios::binary);
        output << "{\"meta\":";
        return output ? 0 : 1;
      }
    }
    return 1;
  }

  if (argc == 5 && (std::string_view(argv[1]) == "--samply" ||
                    std::string_view(argv[1]) == "--perfetto")) {
    const auto backend = std::string_view(argv[1]) == "--samply"
                             ? profiling::tool::samply
                             : profiling::tool::perfetto;
    const auto request = profiling::request{.backend = backend,
                                            .executable = argv[2],
                                            .trace_processor = argv[3],
                                            .output = argv[4],
                                            .workload = {argv[0], "--busy"},
                                            .run_id = "local-control",
                                            .case_id = "profiling/cpu-control",
                                            .seed = 42,
                                            .sample_hertz = 1000,
                                            .timeout = 5s};
    const auto captured = profiling::record(request);
    if (!captured) {
      std::cerr << captured.error() << '\n';
      return 2;
    }
    std::cout << captured->receipt << '\n';

    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--busy") {
    const auto deadline = clock::now() + 300ms;

    while (clock::now() < deadline) {
    }
    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--wait") {
    std::this_thread::sleep_for(10s);

    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--spawn-waiter") {
    const auto descendant = fork();
    if (descendant < 0) {
      return 2;
    }
    if (descendant == 0) {
      std::this_thread::sleep_for(10s);
      return 0;
    }
    std::cout << descendant << '\n';

    return 0;
  }

  if (argc == 3 && std::string_view(argv[1]) == "--echo") {
    std::cout << argv[2] << '\n';
    return 0;
  }

  using namespace boost::ut;
  const std::string executable = fs::absolute(argv[0]).string();

  "native counters scale on matching work and preserve collected zero"_test =
      [] {
        const fixture scratch("counter-scaling");
        const auto file = scratch.directory / "capture.json";

        const auto measured = nlohmann::json::parse(R"({
      "schema_version":1,"scope":"command-and-inherited-tasks","wall_ns":2000,
      "workload_exit":0,"counters":[
        {"event":"cycles","unit":"count","reading":[4000,100,50]},
        {"event":"faults","unit":"count","reading":[0,10,10]},
        {"event":"task-clock","unit":"ns","reading":[0,10,0]}
      ]})");

        std::ofstream(file) << measured.dump();
        const auto report =
            nlohmann::json::parse(profiling::read_counter_capture(file, 200));
        const auto &counters = report.at("counters");

        expect(report.at("status") == "available");
        expect(counters.at(0).at("per_useful_operation") == 40);
        expect(counters.at(0).at("scaled") == 8000);
        expect(counters.at(0).at("multiplexed") == true);
        expect(counters.at(1).at("scaled") == 0);
        expect(counters.at(2).at("reason") == "counter-did-not-run");

        const auto untranslated =
            nlohmann::json::parse(profiling::read_counter_capture(file));
        expect(untranslated.at("counters").at(0).contains("normalization"));
      };

  "native counters distinguish denial and malformed timing"_test = [] {
    const fixture scratch("counter-errors");
    const auto file = scratch.directory / "capture.json";
    auto measured = nlohmann::json::parse(R"({
      "schema_version":1,"scope":"command-and-inherited-tasks","wall_ns":2000,
      "workload_exit":0,"counters":[
        {"event":"cycles","unit":"count","open_errno":13},
        {"event":"task-clock","unit":"ns","reading":[4,10,20]}
      ]})");
    std::ofstream(file) << measured.dump();
    const auto report =
        nlohmann::json::parse(profiling::read_counter_capture(file));

    expect(report.at("reason") == "invalid-counter-data");
    expect(report.at("counters").at(0).at("reason") == "permission-denied");
    expect(report.at("counters").at(1).at("reason") ==
           "malformed-counter-read");

    measured["workload_exit"] = 1;
    std::ofstream(file) << measured.dump();
    const auto failed =
        nlohmann::json::parse(profiling::read_counter_capture(file));
    expect(failed.at("reason") == "workload-failed");

    measured["counters"].push_back(measured["counters"].at(0));
    std::ofstream(file) << measured.dump();
    const auto repeated =
        nlohmann::json::parse(profiling::read_counter_capture(file));
    expect(repeated.at("reason") == "invalid-native-counter-schema");
  };

  "test_scaled_and_normalized_in_same_scope"_test = [] {
    const auto record = legacy_counter({{"reading", {240, 100, 40}}}, 12);
    expect(record.at("status") == "available");
    expect(record.at("scaling_ratio") == nlohmann::json({100, 40}));
    expect(record.at("scaled") == 600);
    expect(record.at("per_useful_operation") == 50);
    expect(record.at("multiplexed") == true);
  };

  "test_zero_counter_and_zero_running_are_distinct"_test = [] {
    const auto zero = legacy_counter({{"reading", {0, 100, 100}}});
    expect(zero.at("scaled") == 0);

    const auto stopped = legacy_counter({{"reading", {0, 100, 0}}});
    expect(stopped.at("reason") == "counter-did-not-run");
    expect(!stopped.contains("scaled"));
  };

  "test_bad_timing_and_absent_work_do_not_fabricate_values"_test = [] {
    const auto bad = legacy_counter({{"reading", {1, 10, 11}}});
    expect(bad.at("status") == "invalid");

    const auto no_work = legacy_counter({{"reading", {1, 10, 10}}}, 0);
    expect(!no_work.contains("per_useful_operation"));
  };

  "test_kernel_errors_are_classified"_test = [] {
    const std::vector<std::pair<int, std::string>> failures{
        {EPERM, "permission-denied"},
        {EACCES, "permission-denied"},
        {EOPNOTSUPP, "unsupported"},
        {EMFILE, "open-failed"}};
    for (const auto &[error, reason] : failures) {
      const auto record = legacy_counter({{"open_errno", error}});
      expect(record.at("reason") == reason);
    }
  };

  "test_external_stat_preserves_unavailable_and_rounded_scaling"_test = [] {
    const fixture scratch("stat-scaling");
    const auto file = scratch.directory / "stat.csv";
    std::ofstream(file) << "240;;cycles:u;40;40.00;;\n"
                           "<not supported>;;ref-cycles:u;0;0.00;;\n"
                           "1;;third;7;3;;\n"
                           "0.000000001;;tiny;1;100.000;;\n";

    const auto raw_report = profiling::read_stat_capture(file);
    const auto report = nlohmann::json::parse(raw_report);
    expect(report.at("status") == "available");

    const auto &counters = report.at("counters");
    expect(counters.at(0).at("scaled_estimate_decimal") == "6E+2");
    expect(!counters.at(0).contains("time_enabled_ns"));
    expect(counters.at(1).at("reason") == "not-supported");
    expect(counters.at(2).at("scaled_estimate_decimal") ==
           "33.33333333333333333333333333");
    expect(counters.at(3).at("scaled_estimate_decimal") == "1E-9");
  };

  "stat counters round intermediate decimal operations"_test = [] {
    const fixture scratch("stat-rounding");
    const auto file = scratch.directory / "stat.csv";
    std::ofstream(file) << "99999999999999999999999999995;;large;1;2\n";

    const auto raw_report = profiling::read_stat_capture(file);
    const auto report = nlohmann::json::parse(raw_report);
    expect(report.at("counters").at(0).at("scaled_estimate_decimal") ==
           "5.00000000000000000000000000E+30");
  };

  "stat counters reject malformed and missing input"_test = [] {
    const fixture scratch("stat-invalid");
    const auto file = scratch.directory / "stat.csv";

    const auto missing = profiling::read_stat_capture(file);
    auto report = nlohmann::json::parse(missing);
    expect(report.at("reason") == "missing-stat-output");
    const auto directory = scratch.directory;

    const auto directory_report = profiling::read_stat_capture(directory);
    report = nlohmann::json::parse(directory_report);
    expect(report.at("reason") == "missing-stat-output");

    std::ofstream(file) << "1;;event;1;101\n";
    report = nlohmann::json::parse(profiling::read_stat_capture(file));
    expect(report.at("reason") == "malformed-stat-counter");

    std::ofstream(file) << "1;;event\n";
    report = nlohmann::json::parse(profiling::read_stat_capture(file));
    expect(report.at("reason") == "malformed-stat-output");

    std::ofstream(file, std::ios::binary) << "1;;event;1;1\n" << char(0xff);
    report = nlohmann::json::parse(profiling::read_stat_capture(file));
    expect(report.at("reason") == "missing-stat-output");
  };

  "stat counters accept signed and underscored running times"_test = [] {
    const fixture scratch("stat-integer");
    const auto file = scratch.directory / "stat.csv";
    std::ofstream(file) << "1;;__running__; +1_000 ;1\n"
                           "0;;zero;-0;50\n";

    const auto raw_report = profiling::read_stat_capture(file);
    const auto report = nlohmann::json::parse(raw_report);

    expect(report.at("counters").at(0).at("event") == "__running__");
    expect(report.at("counters").at(0).at("running_ns") == 1000);
    expect(report.at("counters").at(1).at("reason") == "counter-did-not-run");
  };

  "test_partial_recording_reports_dropped_event"_test = [] {
    const auto partial = nlohmann::json::parse(profiling::record_event_results(
        {"ibs_op//u", "cycles", "instructions"},
        std::vector<std::string>{"cycles:u"},
        "Failure to open event 'ibs_op//u' in per-thread mode"));

    expect(partial.at(0).at("reason") == "unsupported-event-scope");

    const nlohmann::json retained = {{"event", "cycles"},
                                     {"status", "available"}};
    expect(partial.at(1) == retained);
    expect(partial.at(2).at("reason") == "event-not-retained");

    const auto missing = profiling::record_event_results(
        {"cycles"}, std::nullopt, "PERMISSION DENIED");
    const auto unavailable = nlohmann::json::parse(missing);
    expect(unavailable.at(0).at("reason") == "permission-denied");

    const std::string error = "cycles: sys_perf_event_open() invalid argument";
    const auto bad_open =
        profiling::record_event_results({"cycles"}, std::nullopt, error);
    const auto invalid = nlohmann::json::parse(bad_open);
    expect(invalid.at(0).at("reason") == "event-open-invalid-argument");

    const std::string diagnostic = "cycles: failed\rpermission denied";
    const auto split_lines = profiling::record_event_results(
        {"cycles"}, std::vector<std::string>{}, diagnostic);
    const auto separated = nlohmann::json::parse(split_lines);
    expect(separated.at(0).at("reason") == "event-not-retained");

    const auto slash = nlohmann::json::parse(profiling::record_event_results(
        {"event/"}, std::vector<std::string>{"event/u"}, ""));
    expect(slash.at(0).at("status") == "available");
  };

  "foreground interrupt interrupts the child wait"_test = [executable] {
    const fixture scratch("signal");
    profiling::interrupt_scope foreground;
    expect(fatal(foreground.install()));

    const std::vector<std::string> command{executable, "--wait"};
    auto child = profiling::child_process::launch(
        command, scratch.directory / "out", scratch.directory / "err");
    expect(fatal(child.has_value()));
    expect(eq(std::raise(SIGINT), 0));

    const auto status = child->wait_until(
        clock::now() + 2s, profiling::interrupt_scope::interrupted);
    expect(fatal(!status.has_value()));
    expect(eq(status.error(), std::string("interrupted by SIGINT")));
  };

  "process group cleanup reaches a descendant after its leader exits"_test =
      [executable] {
        const fixture scratch("descendant");
        const auto output = scratch.directory / "out";
        const std::vector<std::string> command{executable, "--spawn-waiter"};
        fs::path descendant;

        {
          auto child = profiling::child_process::launch(
              command, output, scratch.directory / "err");
          expect(fatal(child.has_value()));

          const auto status =
              child->wait_until(clock::now() + 2s, never_interrupted);
          expect(fatal(status.has_value()));
          expect(fatal(status->success()));

          std::ifstream input(output);
          pid_t pid{};
          input >> pid;
          expect(fatal(pid > 0));
          descendant = fs::path("/proc") / std::to_string(pid) / "stat";
          expect(fs::exists(descendant));
        }

        bool gone = false;
        const auto deadline = clock::now() + 2s;

        do {
          std::ifstream state(descendant);
          std::string line;
          std::getline(state, line);
          const auto prefix = line.rfind(") ");

          // The orphan can remain a zombie until PID 1 reaps it.
          const auto ready = line.empty() || (prefix != std::string::npos &&
                                              prefix + 2 < line.size() &&
                                              line[prefix + 2] == 'Z');

          if (ready) {
            gone = true;
            break;
          }

          std::this_thread::sleep_for(10ms);
        } while (clock::now() < deadline);

        expect(gone);
      };

  "process forwards literal arguments"_test = [executable] {
    const fixture scratch("argv");
    const std::string literal = "spaces; quotes \" and $(shell)";
    const std::vector<std::string> command{executable, "--echo", literal};
    auto child = profiling::child_process::launch(
        command, scratch.directory / "out", scratch.directory / "err");
    expect(fatal(child.has_value()));

    const auto result = child->wait_until(clock::now() + 2s, never_interrupted);
    expect(fatal(result.has_value()));
    expect(result->success());
    expect(eq(read_line(scratch.directory / "out"), literal));
  };

  "process times out or is interrupted and can be stopped"_test = [executable] {
    const fixture scratch("timeout");
    const std::vector<std::string> command{executable, "--wait"};
    auto child = profiling::child_process::launch(
        command, scratch.directory / "out", scratch.directory / "err");
    expect(fatal(child.has_value()));

    const auto timeout =
        child->wait_until(clock::now() + 20ms, never_interrupted);
    expect(fatal(!timeout.has_value()));
    expect(eq(timeout.error(), std::string("child process timed out")));

    const auto interrupt =
        child->wait_until(clock::now() + 1s, already_interrupted);
    expect(fatal(!interrupt.has_value()));
    expect(eq(interrupt.error(), std::string("interrupted by SIGINT")));
    expect(child->signal_group(SIGTERM).has_value());

    const auto result = child->wait_until(clock::now() + 2s, never_interrupted);
    expect(fatal(result.has_value()));
    expect(eq(result->signal, SIGTERM));
  };

  "capture rejects a missing executable"_test = [executable] {
    const fixture scratch("missing");
    const auto request = profiling::request{
        .backend = profiling::tool::samply,
        .executable = (scratch.directory / "missing-binary").string(),
        .trace_processor = {},
        .output = scratch.directory / "profile",
        .workload = {executable, "--busy"},
        .run_id = "unit",
        .case_id = "cpu/control",
        .seed = 1};

    const auto result = profiling::record(request);
    expect(fatal(!result.has_value()));
    expect(result.error().contains("version: launch"));
    expect(!fs::exists(request.output / "samply.json"));
  };

  "capture rejects and removes a truncated profile"_test = [executable] {
    const fixture scratch("truncated");
    const auto request =
        profiling::request{.backend = profiling::tool::samply,
                           .executable = executable,
                           .trace_processor = {},
                           .output = scratch.directory / "profile",
                           .workload = {executable, "--busy"},
                           .run_id = "unit",
                           .case_id = "cpu/control",
                           .seed = 1};

    const auto result = profiling::record(request);
    expect(fatal(!result.has_value()));
    expect(result.error().contains("incomplete or invalid JSON"));
    expect(!fs::exists(request.output / "samply.json"));
    expect(!fs::exists(request.output / ".partial-samply.json"));
    expect(fs::is_regular_file(request.output / "capture.json"));
  };

  "capture rejects invalid ftrace instance names"_test = [executable] {
    const fixture scratch("instance");
    for (const auto *name : {"../outside", "bad\"value", "hyp", "hypervisor"}) {
      const auto request =
          profiling::request{.backend = profiling::tool::perfetto,
                             .executable = executable,
                             .trace_processor = {},
                             .output = scratch.directory / "profile",
                             .workload = {executable, "--busy"},
                             .run_id = "unit",
                             .case_id = "cpu/control",
                             .seed = 1,
                             .ftrace_instance = name};

      const auto result = profiling::record(request);
      expect(fatal(!result.has_value()));
      expect(
          eq(result.error(),
             std::string("expected a private Perfetto ftrace instance name")));
      expect(!fs::exists(request.output));
    }
  };

  "capture rejects an existing output directory"_test = [executable] {
    const fixture scratch("output");
    const auto request =
        profiling::request{.backend = profiling::tool::perfetto,
                           .executable = "unused",
                           .trace_processor = {},
                           .output = scratch.directory,
                           .workload = {executable, "--busy"},
                           .run_id = "unit",
                           .case_id = "cpu/control",
                           .seed = 1};

    const auto result = profiling::record(request);
    expect(fatal(!result.has_value()));
    expect(eq(result.error(),
              std::string("profile output directory already exists")));
  };

  return cfg<override>.run();
}
