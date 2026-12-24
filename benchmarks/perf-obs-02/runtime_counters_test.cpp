#include "affine_fixture.hpp"

#include <algorithm>
#include <boost/ut.hpp>
#include <cstdint>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using json = nlohmann::json;
using flow::bench::perf_obs02::fixture;

json run_diagnostic(const fixture &test, const char *arm, unsigned count,
                    unsigned segment, unsigned inflight) {
  const auto result =
      test.invoke({arm, std::to_string(count), "4097", std::to_string(segment),
                   std::to_string(inflight), "--diagnostic"});
  if (result.exit_code != 0 && result.exit_code != 1)
    throw std::runtime_error("diagnostic fixture failed to run");
  const auto receipt = result.receipt(result.exit_code);

  if (result.exit_code == 1 &&
      receipt.at("invalid_reason") != "requested_overlap_not_proven")
    throw std::runtime_error("unexpected fixture invalid_reason: " +
                             receipt.at("invalid_reason").dump());
  return receipt;
}
} // namespace

int main(int argc, char **argv) try {
  if (argc != 2)
    return 2;
  using namespace boost::ut;
  const std::string binary = argv[1];

  "sampled runtime phases include real kernel and queue"_test = [binary] {
    fixture f(binary);

    for (const char *arm : {"ts-managed", "ves-registered"}) {
      const auto receipt = run_diagnostic(f, arm, 2, 4096, 1);
      const auto &samples = receipt.at("phase_samples");

      expect(fatal(samples.is_array()));

      for (const auto &sample : samples) {
        const auto &phase = sample.at("runtime_phases");
        const auto time = [&](const char *key) {
          return phase.at(key).get<std::int64_t>();
        };
        expect(time("submit_ns") <= time("first_queue_ns"));
        expect(time("first_queue_ns") <= time("first_eligible_ns"));
        expect(time("first_kernel_start_ns") <= time("first_kernel_end_ns"));
        expect(time("first_kernel_end_ns") <= time("completion_publish_ns"));
        expect(time("completion_publish_ns") <= time("wait_return_ns"));
        if (std::string_view(arm) == "ves-registered") {
          expect(!phase.at("first_lease_acquire_ns").is_null());
          expect(!phase.at("last_lease_release_ns").is_null());
        }
      }
    }
  };

  "private small segment geometry matches task route"_test = [binary] {
    fixture f(binary);

    for (unsigned segment : {8, 32, 128, 512, 2048, 4096}) {
      const auto ts = run_diagnostic(f, "ts-managed", 3, segment, 2);
      const auto ves = run_diagnostic(f, "ves-registered", 3, segment, 2);

      expect(ts.at("checksum") == ves.at("checksum"));
      expect(ves.at("runtime_counters").at("totals").at("segments") ==
             3 * ((4097 + segment - 1) / segment));
    }
  };

  "registered counts include every segment"_test = [binary] {
    fixture f(binary);
    const auto receipt = run_diagnostic(f, "ves-registered", 8, 4096, 4);
    const auto &counters = receipt.at("runtime_counters");

    expect(counters.at("overflow") == false);

    const auto &totals = counters.at("totals");

    expect(totals.at("submission_attempts") == receipt.at("attempts"));
    expect(totals.at("queue_attempts").get<std::int64_t>() >= 8);
    expect(totals.at("queue_accepted") == 8);
    expect(totals.at("segments") == 16);
    expect(totals.at("segment_admissions") == 16);
    expect(totals.at("segment_settlements") == 16);
    expect(totals.at("completions") == 8);
    expect(totals.at("lease_acquisitions").get<std::int64_t>() > 0);
    expect(totals.at("lease_releases").get<std::int64_t>() > 0);

    const auto &unsupported = receipt.at("unsupported_counters");

    expect(std::ranges::find(unsupported, "wakeups") != unsupported.end());
    expect(std::ranges::find(unsupported, "fabric_notify_one_calls") ==
           unsupported.end());
    std::int64_t segments = 0, notify = 0;
    bool have_cpu_sample = false;
    const auto &threads = counters.at("threads");

    expect(fatal(threads.is_array()));

    for (const auto &thread : threads) {
      segments += thread.at("counts").at("segments").get<std::int64_t>();
      notify +=
          thread.at("counts").at("fabric_notify_one_calls").get<std::int64_t>();
      expect(thread.contains("thread_cpu_samples"));
      expect(thread.contains("thread_cpu_valid"));
      expect(thread.contains("sampled_thread_cpu_ns"));

      const auto &cpu = thread.at("sampled_thread_cpu_ns");

      if (thread.at("thread_cpu_valid").get<bool>()) {
        expect(thread.at("thread_cpu_samples").get<std::int64_t>() >= 2);
        expect(cpu.is_number_integer());
        expect(cpu.get<std::int64_t>() >= 0);
        have_cpu_sample = true;
      } else {
        expect(cpu.is_null());
      }
    }
    expect(totals.at("segments") == segments);
    expect(totals.at("fabric_notify_one_calls") == notify);
    expect(have_cpu_sample);
  };

  return cfg<override>.run();
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';

  return 1;
}
