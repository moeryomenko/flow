#include "counters.hpp"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <string_view>
#include <system_error>
#include <utility>

namespace flow::bench::profiling {
namespace {

using json = nlohmann::json;
constexpr std::string_view process_scope = "command-and-inherited-tasks";

bool nonnegative_integer(const json &value) {
  return value.is_number_unsigned() ||
         (value.is_number_integer() && value.get<std::int64_t>() >= 0);
}

bool integer_field(const json &record, std::string_view key) {
  const auto field = record.find(key);

  return field != record.end() && field->is_number_integer();
}

json invalid(std::string_view reason) {
  return {{"schema_version", 1}, {"status", "invalid"}, {"reason", reason}};
}

void status(json &record, std::string_view state, std::string_view reason) {
  record["status"] = state;
  record["reason"] = reason;
}

std::string_view open_error(const json &error) {
  if (error == EACCES || error == EPERM) {
    return "permission-denied";
  }

  if (error == ENOSYS || error == EOPNOTSUPP) {
    return "unsupported";
  }

  return "open-failed";
}

json evaluate_counter(const json &event, std::optional<std::uint64_t> work) {
  json result{{"event", event.at("event")}, {"unit", event.at("unit")}};
  if (integer_field(event, "read_errno")) {
    status(result, "unavailable", "read-failed");
    result["errno"] = event.at("read_errno");

    return result;
  }

  if (integer_field(event, "open_errno")) {
    const auto &error = event.at("open_errno");

    status(result, "unavailable", open_error(error));
    result["errno"] = error;

    return result;
  }

  const auto reading = event.find("reading");
  if (reading == event.end() || !reading->is_array()) {
    status(result, "invalid", "invalid-native-counter-schema");

    return result;
  }
  if (reading->size() != 3 ||
      !std::ranges::all_of(*reading, nonnegative_integer)) {
    status(result, "invalid", "malformed-counter-read");

    return result;
  }

  const auto raw = reading->at(0).get<std::uint64_t>();

  const auto enabled = reading->at(1).get<std::uint64_t>();

  const auto running = reading->at(2).get<std::uint64_t>();
  if (running > enabled) {
    status(result, "invalid", "malformed-counter-read");

    return result;
  }

  result["raw"] = raw;
  result["time_enabled_ns"] = enabled;

  result["time_running_ns"] = running;
  if (running == 0) {
    status(result, "unavailable", "counter-did-not-run");

    return result;
  }

  const auto scaled = static_cast<double>(static_cast<long double>(raw) *
                                          static_cast<long double>(enabled) /
                                          static_cast<long double>(running));

  result["status"] = "available";
  result["scaled"] = enabled == running ? json(raw) : json(scaled);
  result["scaling_ratio"] = {enabled, running};

  result["multiplexed"] = enabled != running;
  if (work && *work > 0) {
    result["useful_operations"] = *work;
    result["per_useful_operation"] =
        enabled == running
            ? static_cast<double>(static_cast<long double>(raw) /
                                  static_cast<long double>(*work))
            : scaled / static_cast<double>(*work);
  } else {
    result["normalization"] = {
        {"status", "unavailable"},
        {"reason", "positive-matching-useful-work-required"}};
  }

  return result;
}

json evaluate(json capture, std::optional<std::uint64_t> work) {
  if (!capture.is_object() || !integer_field(capture, "schema_version") ||
      capture.at("schema_version") != 1 || !capture.contains("scope") ||
      capture.at("scope") != process_scope || !capture.contains("wall_ns") ||
      !nonnegative_integer(capture.at("wall_ns")) ||
      !integer_field(capture, "workload_exit") ||
      !capture.contains("counters") || !capture.at("counters").is_array()) {
    return invalid("invalid-native-report-schema");
  }

  std::set<std::string> seen;

  auto counters = json::array();

  for (const auto &event : capture.at("counters")) {
    if (!event.is_object() || !event.contains("event") ||
        !event.at("event").is_string() || !event.contains("unit") ||
        (event.at("unit") != "count" && event.at("unit") != "ns") ||
        !seen.insert(event.at("event").get<std::string>()).second) {
      return invalid("invalid-native-counter-schema");
    }

    counters.push_back(evaluate_counter(event, work));
  }

  const auto has_status = [&](std::string_view state) {
    return std::ranges::any_of(counters, [state](const auto &counter) {
      return counter.at("status") == state;
    });
  };

  if (capture.at("workload_exit") != 0) {
    status(capture, "invalid", "workload-failed");
  } else if (has_status("invalid")) {
    status(capture, "invalid", "invalid-counter-data");
  } else if (has_status("available")) {
    capture["status"] = "available";
  } else {
    status(capture, "unavailable", "no-observed-counters");
  }

  capture["counters"] = std::move(counters);

  return capture;
}

} // namespace

std::string read_counter_capture(const std::filesystem::path &path,
                                 std::optional<std::uint64_t> useful_work) {
  constexpr std::uintmax_t maximum = 1024 * 1024;

  std::error_code error;

  const auto size = std::filesystem::file_size(path, error);
  if (error || size > maximum) {
    return invalid("missing-or-invalid-native-report").dump() + '\n';
  }

  std::ifstream input(path, std::ios::binary);

  std::string raw(size, '\0');

  input.read(raw.data(), static_cast<std::streamsize>(raw.size()));
  if (!input || input.peek() != std::char_traits<char>::eof()) {
    return invalid("missing-or-invalid-native-report").dump() + '\n';
  }

  auto parsed = json::parse(raw, nullptr, false);
  if (parsed.is_discarded()) {
    return invalid("missing-or-invalid-native-report").dump() + '\n';
  }

  return evaluate(std::move(parsed), useful_work).dump() + '\n';
}

std::string
record_event_results(const std::vector<std::string> &requested,
                     const std::optional<std::vector<std::string>> &observed,
                     std::string_view diagnostics) {
  const auto failure = [](std::string text) -> std::string_view {
    std::ranges::transform(text, text.begin(), [](unsigned char ch) {
      return static_cast<char>(std::tolower(ch));
    });
    for (const auto *phrase :
         {"permission denied", "operation not permitted", "no permissions",
          "access to performance monitoring and observability "
          "operations is limited"}) {
      if (text.contains(phrase)) {
        return "permission-denied";
      }
    }

    if (text.contains("in per-thread mode")) {
      return "unsupported-event-scope";
    }
    if (text.contains("sys_perf_event_open()") &&
        text.contains("invalid argument")) {
      return "event-open-invalid-argument";
    }

    return "recording-failed";
  };

  auto results = json::array();

  for (const auto &event : requested) {
    const auto variant = event + (event.ends_with('/') ? "u" : ":u");
    if (observed && std::ranges::any_of(*observed, [&](const auto &name) {
          return name == event || name == variant;
        })) {
      results.push_back({{"event", event}, {"status", "available"}});
      continue;
    }

    std::string related;

    std::size_t start = 0;

    for (std::size_t pos = 0; pos <= diagnostics.size();) {
      std::size_t separator = 0;
      if (pos == diagnostics.size()) {
        separator = 1;
      } else if (diagnostics[pos] == '\r' || diagnostics[pos] == '\n' ||
                 diagnostics[pos] == '\v' || diagnostics[pos] == '\f' ||
                 (diagnostics[pos] >= '\x1c' && diagnostics[pos] <= '\x1e')) {
        separator = diagnostics[pos] == '\r' && pos + 1 < diagnostics.size() &&
                            diagnostics[pos + 1] == '\n'
                        ? 2
                        : 1;
      } else if (diagnostics.substr(pos, 2) == "\xc2\x85") {
        separator = 2;
      } else if (diagnostics.substr(pos, 3) == "\xe2\x80\xa8" ||
                 diagnostics.substr(pos, 3) == "\xe2\x80\xa9") {
        separator = 3;
      }
      if (separator == 0) {
        ++pos;
        continue;
      }

      const auto line = diagnostics.substr(start, pos - start);
      if (line.contains(event) || line.contains(variant)) {
        related.append(line);
        related += '\n';
      }

      pos += separator;
      start = pos;
    }

    auto reason = failure(related);
    if (reason == "recording-failed") {
      reason =
          observed ? "event-not-retained" : failure(std::string(diagnostics));
    }

    results.push_back(
        {{"event", event}, {"status", "unavailable"}, {"reason", reason}});
  }

  return results.dump() + '\n';
}

} // namespace flow::bench::profiling
