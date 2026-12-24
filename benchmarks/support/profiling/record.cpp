#include "record.hpp"

#include "child_process.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <sstream>
#include <string_view>
#include <unistd.h>

namespace flow::bench::profiling {
namespace {

using namespace std::chrono_literals;
using clock = std::chrono::steady_clock;
using json = nlohmann::json;
using path = std::filesystem::path;

struct readiness_pipe {
  int descriptors[2]{-1, -1};

  void close_writer() {
    close(descriptors[1]);
    descriptors[1] = -1;
  }

  ~readiness_pipe() {
    for (auto descriptor : descriptors) {
      if (descriptor != -1) {
        close(descriptor);
      }
    }
  }
};

struct temporary_artifact {
  path file;

  ~temporary_artifact() {
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
  }
};

std::string read_text(const path &file, std::streamsize limit = 64 * 1024) {
  std::ifstream input(file, std::ios::binary);

  std::string result(static_cast<std::size_t>(limit), '\0');
  input.read(result.data(), limit);
  result.resize(static_cast<std::size_t>(input.gcount()));

  return result;
}

std::expected<void, std::string> write_text(const path &file,
                                            std::string_view text) {
  std::ofstream output(file, std::ios::binary);
  output << text;

  output.close();
  if (!output) {
    return std::unexpected("cannot write " + file.string());
  }

  return {};
}

std::string failed_status(child_status status) {
  return status.signal == 0 ? std::format("exit {}", status.exit_code)
                            : std::format("signal {}", status.signal);
}

std::expected<std::string, std::string>
invoke(const std::vector<std::string> &command, const path &output,
       std::string_view step, std::chrono::milliseconds timeout) {
  const auto stdout_path = output / (std::string(step) + ".stdout");
  const auto stderr_path = output / (std::string(step) + ".stderr");

  auto child = child_process::launch(command, stdout_path, stderr_path);
  if (!child) {
    return std::unexpected(std::string(step) + ": " + child.error());
  }

  const auto status =
      child->wait_until(clock::now() + timeout, interrupt_scope::interrupted);
  if (!status) {
    return std::unexpected(std::string(step) + ": " + status.error());
  }
  if (!status->success()) {
    return std::unexpected(std::format("{} ({}): {}", step,
                                       failed_status(*status),
                                       read_text(stderr_path, 4096)));
  }

  return read_text(stdout_path);
}

std::string first_line(const std::string &text) {
  return text.substr(0, text.find_first_of("\r\n"));
}

std::expected<json, std::string> read_profile(const path &file) {
  std::error_code error;

  const auto bytes = std::filesystem::file_size(file, error);
  if (error || bytes == 0 || bytes > 256 * 1024 * 1024) {
    return std::unexpected(
        "Samply profile is missing, empty, or larger than 256 MiB");
  }

  std::ifstream input(file, std::ios::binary);

  auto profile = json::parse(input, nullptr, false);
  if (profile.is_discarded() || !profile.is_object() ||
      !profile.contains("meta") || !profile.contains("threads") ||
      !profile["threads"].is_array()) {
    return std::unexpected("Samply profile is incomplete or invalid JSON");
  }

  return profile;
}

std::expected<void, std::string> samply(const request &input, const path &file,
                                        json &receipt) {
  const auto help = invoke({input.executable, "record", "--help"}, input.output,
                           "samply-capabilities", 5s);
  if (!help) {
    return std::unexpected(help.error());
  }
  if (!help->contains("--save-only") || !help->contains("--rate") ||
      !help->contains("--output")) {
    return std::unexpected(
        "Samply record lacks the required file-only recording flags");
  }

  std::vector<std::string> command{input.executable,
                                   "record",
                                   "--save-only",
                                   "--rate",
                                   std::to_string(input.sample_hertz),
                                   "--output",
                                   file.string(),
                                   "--"};

  command.insert(command.end(), input.workload.begin(), input.workload.end());
  if (const auto output =
          invoke(command, input.output, "samply-record", input.timeout);
      !output) {
    return std::unexpected(output.error());
  }

  const auto profile = read_profile(file);
  if (!profile) {
    return std::unexpected(profile.error());
  }

  receipt["frequency_hz"] = input.sample_hertz;
  receipt["pids"] = json::array();
  receipt["sampled_threads"] = json::array();

  std::optional<std::string> target_pid;

  if (input.validate_workload) {
    const auto pid = input.validate_workload();
    if (!pid) {
      return std::unexpected(pid.error());
    }

    target_pid = std::to_string(*pid);
    receipt["target_pid"] = *pid;
  }

  const path target = input.workload.front();

  for (const auto &thread : (*profile)["threads"]) {
    if (!thread.is_object() || !thread.contains("processName") ||
        !thread["processName"].is_string() || !thread.contains("pid") ||
        !thread.contains("tid") || !thread.contains("samples") ||
        !thread["samples"].is_object() ||
        !thread["samples"].contains("length") ||
        !thread["samples"]["length"].is_number_unsigned() ||
        thread["samples"]["length"] == 0) {
      continue;
    }

    const path process_name = thread["processName"].get<std::string>();

    const auto &pid = thread["pid"];

    const auto &tid = thread["tid"];

    if (process_name.filename() != target.filename() ||
        (!pid.is_string() && !pid.is_number_unsigned()) ||
        (!tid.is_string() && !tid.is_number_unsigned())) {
      continue;
    }

    const auto pid_text = pid.is_string() ? pid.get<std::string>() : pid.dump();
    if (target_pid && pid_text.substr(0, pid_text.find('.')) != *target_pid) {
      continue;
    }

    auto &pids = receipt["pids"];

    if (std::ranges::find(pids, pid) == pids.end()) {
      pids.push_back(pid);
    }

    receipt["sampled_threads"].push_back(
        {{"pid", pid}, {"tid", tid}, {"samples", thread["samples"]["length"]}});
  }

  if (receipt["pids"].empty()) {
    return std::unexpected("Samply captured no sampled thread for " +
                           target.string());
  }

  receipt["symbolization"] = {{"mode", "default local lookup"},
                              {"per_cpu_threads", false},
                              {"presymbolicate", false}};
  receipt["local_viewer_argv"] = {input.executable, "load", "samply.json"};

  return {};
}

std::expected<void, std::string> wait_for_producers(int reader,
                                                    child_process &child) {
  const auto deadline = clock::now() + 30s;
  pollfd readiness{reader, POLLIN, 0};

  for (;;) {
    if (interrupt_scope::interrupted()) {
      return std::unexpected("interrupted by SIGINT before Perfetto was ready");
    }

    if (clock::now() >= deadline) {
      return std::unexpected("timed out waiting for Perfetto data sources");
    }

    const auto result = poll(&readiness, 1, 25);
    if (result > 0) {
      unsigned char code = 1;
      if (read(reader, &code, 1) == 1 && code == 0) {
        return {};
      }

      return std::unexpected(
          "Perfetto did not confirm that its data sources started");
    }

    if (result < 0 && errno != EINTR) {
      return std::unexpected("cannot poll Perfetto readiness descriptor");
    }

    const auto status = child.poll();
    if (!status || *status) {
      return std::unexpected("Perfetto exited before its data sources started");
    }
  }
}

std::expected<void, std::string> inspect_trace(const request &input,
                                               const path &file, pid_t pid,
                                               json &receipt) {
  const auto sql = std::format(R"sql(
        WITH target AS (
            SELECT t.tid, t.utid FROM thread t JOIN process p USING (upid)
            WHERE p.pid = {}
        ), totals AS (
            SELECT target.tid AS tid,
                SUM(CASE WHEN state IN ('R', 'R+') THEN dur ELSE 0 END) AS runnable_ns,
                SUM(CASE WHEN state = 'Running' THEN dur ELSE 0 END) AS on_cpu_ns
            FROM target JOIN thread_state USING (utid)
            WHERE dur >= 0 GROUP BY target.tid
        ), loss AS (
            SELECT name, idx, severity, value FROM stats
            WHERE severity IN ('data_loss', 'error') AND value > 0
        )
        SELECT json_object('threads', COALESCE((SELECT json_group_array(json_object(
            'tid', tid, 'runnable_ns', runnable_ns, 'on_cpu_ns', on_cpu_ns))
            FROM totals), '[]'), 'loss', COALESCE((SELECT json_group_array(json_object(
            'name', name, 'index', idx, 'severity', severity, 'value', value))
            FROM loss), '[]')) AS profile_result;
    )sql",
                               pid);

  const auto result =
      invoke({input.trace_processor, "query", file.string(), sql}, input.output,
             "perfetto-analysis", 30s);
  if (!result) {
    return std::unexpected(result.error());
  }
  // The pinned query CLI emits one quoted CSV column for this result.
  std::istringstream lines(*result);

  std::string header;

  std::string row;
  if (!std::getline(lines, header) || !header.contains("profile_result") ||
      !std::getline(lines, row) || row.size() < 2 || row.front() != '"' ||
      row.back() != '"') {
    return std::unexpected(
        "Perfetto trace processor returned an invalid result row");
  }

  std::string document;
  for (std::size_t index = 1; index < row.size() - 1; ++index) {
    document.push_back(row[index]);
    if (row[index] == '"' && index + 1 < row.size() - 1 &&
        row[index + 1] == '"') {
      ++index;
    }
  }

  const auto metrics = json::parse(document, nullptr, false);
  if (metrics.is_discarded() || !metrics.is_object() ||
      !metrics.contains("loss") || !metrics["loss"].is_array() ||
      !metrics.contains("threads") || !metrics["threads"].is_array() ||
      metrics["threads"].empty()) {
    return std::unexpected(
        "Perfetto captured no scheduling data for the target PID");
  }

  receipt["pids"] = {pid};

  receipt["scheduling"] = metrics["threads"];

  receipt["loss_indicators"] = metrics["loss"];
  if (!metrics["loss"].empty()) {
    return std::unexpected("Perfetto reported trace loss or parser errors");
  }

  receipt["lost_events"] = std::uint64_t{0};

  return {};
}

std::expected<void, std::string> perfetto(const request &input,
                                          const path &file, json &receipt) {
  const auto help = invoke({input.executable, "--help"}, input.output,
                           "perfetto-capabilities", 5s);
  // perfetto emits help on stderr and some releases return an error status.
  const auto help_output =
      (help ? *help : std::string{}) +
      read_text(input.output / "perfetto-capabilities.stderr");
  if (!help_output.contains("--notify-fd") ||
      !help_output.contains("--no-clobber")) {
    return std::unexpected(
        "Perfetto lacks reliable readiness and no-clobber flags");
  }

  const auto query = invoke({input.executable, "--query"}, input.output,
                            "perfetto-service", 5s);
  if (!query) {
    return std::unexpected(query.error());
  }
  if (!query->contains("linux.ftrace") ||
      !query->contains("linux.process_stats")) {
    return std::unexpected(
        "Perfetto service lacks linux.ftrace or linux.process_stats");
  }

  const auto config = input.output / "perfetto.pbtxt";
  const auto instance =
      input.ftrace_instance.empty()
          ? std::string{}
          : std::format("  instance_name: \"{}\"\n", input.ftrace_instance);

  const auto text = std::format(R"pb(
buffers {{ size_kb: 32768 fill_policy: RING_BUFFER }}
duration_ms: {}
flush_period_ms: 250
data_sources {{ config {{ name: "linux.ftrace" ftrace_config {{
{}  ftrace_events: "sched/sched_switch"
  ftrace_events: "sched/sched_waking"
  ftrace_events: "sched/sched_process_fork"
  ftrace_events: "sched/sched_process_exec"
  ftrace_events: "sched/sched_process_exit"
}} }} }}
data_sources {{ config {{ name: "linux.process_stats" process_stats_config {{
  scan_all_processes_on_start: true
}} }} }}
)pb",
                                (input.timeout + 35s).count(), instance);
  if (const auto written = write_text(config, text); !written) {
    return written;
  }

  readiness_pipe readiness;
  if (pipe2(readiness.descriptors, O_CLOEXEC | O_NONBLOCK) != 0) {
    return std::unexpected("cannot create Perfetto readiness pipe");
  }
  constexpr int notification_fd = 9;
  const std::vector<std::string> command{
      input.executable, "--txt",        "--config",
      config.string(),  "--no-clobber", "--out",
      file.string(),    "--notify-fd",  std::to_string(notification_fd)};
  const auto diagnostics = input.output / "perfetto-record.stderr";

  auto child = child_process::launch(
      command, input.output / "perfetto-record.stdout", diagnostics,
      inherited_descriptor{readiness.descriptors[1], notification_fd});
  if (!child) {
    return std::unexpected(child.error());
  }

  readiness.close_writer();

  if (const auto ready = wait_for_producers(readiness.descriptors[0], *child);
      !ready) {
    return std::unexpected(ready.error() + ": " + read_text(diagnostics, 4096));
  }

  auto workload =
      child_process::launch(input.workload, input.output / "workload.stdout",
                            input.output / "workload.stderr");
  if (!workload) {
    return std::unexpected(workload.error());
  }

  const auto workload_status = workload->wait_until(
      clock::now() + input.timeout, interrupt_scope::interrupted);
  if (const auto signal = child->signal_group(SIGINT); !signal) {
    return signal;
  }

  const auto status =
      child->wait_until(clock::now() + 10s, interrupt_scope::interrupted);

  if (!workload_status || !workload_status->success()) {
    return std::unexpected(workload_status ? failed_status(*workload_status)
                                           : workload_status.error());
  }

  if (!status || !status->success()) {
    return std::unexpected(status ? failed_status(*status) + ": " +
                                        read_text(diagnostics, 4096)
                                  : status.error());
  }

  if (input.trace_processor.empty()) {
    return std::unexpected(
        "trace_processor is required to validate the requested trace");
  }

  receipt["config"] = config.filename().string();

  if (input.validate_workload) {
    const auto pid = input.validate_workload();
    if (!pid) {
      return std::unexpected(pid.error());
    }
    if (*pid != workload->pid()) {
      return std::unexpected("Perfetto workload receipt has a different PID");
    }
  }

  receipt["target_pid"] = workload->pid();

  return inspect_trace(input, file, workload->pid(), receipt);
}

} // namespace

std::expected<capture, std::string> record(const request &input) {
  if (input.executable.empty() || input.output.empty() ||
      input.workload.empty() || input.workload.front().empty() ||
      input.run_id.empty() || input.case_id.empty() || input.timeout <= 0ms ||
      input.timeout > 5min || input.sample_hertz == 0) {
    return std::unexpected("invalid profile request");
  }

  if (!input.ftrace_instance.empty() &&
      (input.backend != tool::perfetto || input.ftrace_instance.size() > 64 ||
       input.ftrace_instance == "hyp" ||
       input.ftrace_instance == "hypervisor" ||
       !std::ranges::all_of(input.ftrace_instance, [](char c) {
         return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-';
       }))) {
    return std::unexpected("expected a private Perfetto ftrace instance name");
  }

  interrupt_scope interrupts;
  if (!interrupts.install()) {
    return std::unexpected("cannot install SIGINT handler for profile capture");
  }

  std::error_code error;
  if (!std::filesystem::create_directories(input.output, error)) {
    return std::unexpected(error ? "cannot create profile directory: " +
                                       error.message()
                                 : "profile output directory already exists");
  }

  const auto version =
      invoke({input.executable, "--version"}, input.output, "version", 5s);
  if (!version || first_line(*version).empty()) {
    return std::unexpected(version ? "profiler did not report its version"
                                   : version.error());
  }

  const bool sampling = input.backend == tool::samply;
  const auto artifact_name = sampling ? "samply.json" : "perfetto.trace";
  temporary_artifact pending{input.output / (sampling
                                                 ? ".partial-samply.json"
                                                 : ".partial-perfetto.trace")};
  json receipt{{"schema_version", 1},
               {"run_id", input.run_id},
               {"case_id", input.case_id},
               {"seed", input.seed},
               {"profiler", sampling ? "samply" : "perfetto"},
               {"profiler_version", first_line(*version)},
               {"artifact", artifact_name},
               {"workload_argv", input.workload},
               {"lost_events", nullptr}};
  const auto build_id = invoke({"readelf", "-n", input.workload.front()},
                               input.output, "workload-build-id", 5s);

  constexpr std::string_view label = "Build ID: ";
  if (build_id) {
    const auto position = build_id->find(label);
    if (position != std::string::npos) {
      receipt["build_id"] =
          first_line(build_id->substr(position + label.size()));
    }
  }

  if (!receipt.contains("build_id")) {
    receipt["build_id"] = nullptr;
    receipt["build_id_reason"] =
        build_id ? "ELF has no GNU build ID" : build_id.error();
  }
  if (input.workload_build_id &&
      receipt["build_id"] != *input.workload_build_id) {
    return std::unexpected(
        "profile workload build ID differs from the original run");
  }

  const auto recorded = sampling ? samply(input, pending.file, receipt)
                                 : perfetto(input, pending.file, receipt);
  if (!recorded) {
    receipt["status"] = "blocked";

    receipt["reason"] = recorded.error();
    if (receipt.contains("loss_indicators")) {
      const auto incomplete = input.output / "perfetto-incomplete.trace";

      std::filesystem::rename(pending.file, incomplete, error);
      if (!error) {
        receipt["diagnostic_artifact"] = incomplete.filename().string();
      }
    }

    receipt["artifact"] = nullptr;
    const auto saved =
        write_text(input.output / "capture.json", receipt.dump(2) + '\n');

    return std::unexpected(saved ? recorded.error()
                                 : recorded.error() + "; " + saved.error());
  }

  capture result{input.output / artifact_name,
                 input.output / "capture.json",
                 first_line(*version),
                 std::nullopt,
                 {}};

  if (receipt["lost_events"].is_number_unsigned()) {
    result.lost_events = receipt["lost_events"].get<std::uint64_t>();
  } else {
    result.loss_reason =
        "the saved Samply profile does not expose a loss count";
    receipt["loss_reason"] = result.loss_reason;
  }

  std::filesystem::rename(pending.file, result.artifact, error);
  if (error) {
    return std::unexpected("cannot publish profile artifact: " +
                           error.message());
  }

  receipt["status"] = "recorded";
  if (const auto written = write_text(result.receipt, receipt.dump(2) + '\n');
      !written) {
    return std::unexpected(written.error());
  }

  return result;
}

} // namespace flow::bench::profiling
