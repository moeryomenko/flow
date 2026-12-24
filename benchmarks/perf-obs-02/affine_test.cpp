#include "affine_fixture.hpp"

#include <algorithm>
#include <boost/ut.hpp>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using json = nlohmann::json;
using flow::bench::perf_obs02::fixture;
using flow::bench::perf_obs02::observation;

constexpr const char *managed[] = {"ts-managed", "ves-registered"};
constexpr int tails[] = {7, 9, 31, 33, 4097};

std::string environment(const char *key) {
  const char *value = std::getenv(key);
  if (!value || !*value)
    throw std::invalid_argument(std::string("missing ") + key);

  return value;
}

std::int64_t checksum(int elements) {
  std::int64_t sum = 0;

  for (int i = 0; i < elements; ++i)
    sum += i % 1024 + 3;

  return sum;
}

json run_arm(const fixture &test, const char *arm, int elements, int segment) {
  return test
      .invoke({arm, "3", std::to_string(elements), std::to_string(segment)})
      .receipt(0);
}

json batch(const observation &result, int lanes) {
  auto receipt = result.receipt(lanes == 1 ? 0 : 1);
  if (lanes > 1 &&
      receipt.at("invalid_reason") != "requested_overlap_not_proven")
    throw std::runtime_error("unexpected overlap result: " + result.output);

  return receipt;
}

void check_segments(const json &receipt, int elements, int segment) {
  using namespace boost::ut;
  const auto segments = (elements + segment - 1) / segment;

  expect(receipt.at("segments_per_operation") == segments);
  expect(receipt.at("actual_segments") == segments * 3);
  expect(receipt.at("actual_logical_bytes") == elements * 8 * 3);
}
} // namespace

int main() try {
  using namespace boost::ut;
  const fixture test{environment("PERF_OBS_02_BINARY")};
  const auto runtime = environment("PERF_OBS_02_RUNTIME_COUNTERS");

  if (runtime != "0" && runtime != "1")
    throw std::invalid_argument("invalid runtime counter option");

  "direct and inline tails retain the same checksum"_test = [&] {
    for (int elements : tails) {
      for (int segment : {8, 32, 4096}) {
        for (const char *arm :
             {"direct-full", "direct-segmented", "ts-inline"}) {
          const auto row = run_arm(test, arm, elements, segment);

          expect(row.at("status") == "ok");
          expect(row.at("completed_operations") == 3);
          expect(row.at("elements") == elements);
          expect(row.at("buffer_alignment_bytes") == 64);
          expect(row.at("placement").at("status") == "matched_at_snapshots");
          expect(row.at("checksum") == checksum(elements)) << arm;
        }
      }
    }
  };

  "fixed workload segment geometry matches all supported routes"_test = [&] {
    constexpr int elements = 1310720;

    for (int segment :
         {8, 32, 128, 512, 2048, 4096, 16384, 65536, 262144, elements}) {
      for (const char *arm : {"direct-segmented", "ts-inline", "ts-managed"}) {
        const auto row = run_arm(test, arm, elements, segment);
        check_segments(row, elements, segment);
        expect(row.at("elements") == elements);
        expect(row.at("planned_segments") ==
               ((elements + segment - 1) / segment) * 3);
        expect(row.at("planned_logical_bytes") == elements * 8 * 3);
        expect(row.at("status") == "ok");
      }

      const auto ves =
          test.invoke({"ves-registered", "3", std::to_string(elements),
                       std::to_string(segment)});
      if (segment > 4096 || (runtime == "0" && segment != 4096)) {
        expect(eq(ves.exit_code, 77)) << ves.diagnostic;
        expect(ves.diagnostic.contains("segment"));
      } else {
        check_segments(ves.receipt(0), elements, segment);
      }
    }
  };

  "warm and cold combined footprints retain all bytes"_test = [&] {
    for (int bytes :
         {16 * 1024, 1024 * 1024, 48 * 1024 * 1024, 128 * 1024 * 1024}) {
      const auto elements = bytes / 8;

      for (const char *cache : {"warm", "cold"}) {
        for (const char *arm : managed) {
          const auto row = test.invoke({arm, "1", std::to_string(elements),
                                        "4096", "--cache", cache})
                               .receipt(0);
          expect(row.at("combined_buffer_bytes") == bytes);
          expect(row.at("planned_logical_bytes") == bytes);
          expect(row.at("actual_logical_bytes") == bytes);
          expect(row.at("actual_segments") == (elements + 4095) / 4096);
          expect(row.at("cache_protocol") == cache);
          expect(row.at("status") == "ok");
        }
      }
    }
  };

  "zero length is rejected across routes"_test = [&] {
    for (const char *arm : {"direct-full", "direct-segmented", "ts-inline",
                            "ts-managed", "ves-registered"}) {
      const auto result = test.invoke({arm, "3", "0", "8"});

      expect(eq(result.exit_code, 1));
      expect(result.diagnostic == "workload exceeds execution bounds\n");
    }
  };

  "registered geometry is not simulated"_test = [&] {
    const auto result = test.invoke({"ves-registered", "3", "65537", "65536"});

    expect(eq(result.exit_code, 77));
    expect(result.diagnostic.contains("segment"));
  };

  "managed routes match complete tail buffers"_test = [&] {
    for (int elements : tails) {
      for (const char *arm : managed) {
        const auto row = run_arm(test, arm, elements, 4096);

        expect(row.at("status") == "ok");
        expect(row.at("checksum") == checksum(elements));
        expect(row.at("segments_per_operation") == (elements + 4095) / 4096);
      }
    }
  };

  "bounded in-flight routes have equal work"_test = [&] {
    for (int lanes : {1, 2, 4, 8, 16}) {
      std::vector<json> checksums;

      for (const char *arm : managed) {
        const auto row =
            batch(test.invoke({arm, "32", "33", "4096", std::to_string(lanes)}),
                  lanes);
        expect(row.at("completed_operations") == 32);
        expect(row.at("requested_inflight") == lanes);
        expect(row.at("buffer_alignment_bytes") == 64);
        expect(row.at("placement").at("status") == "matched_at_snapshots");
        expect(row.at("successful_completions") == 32);
        expect(row.at("process_cpu_ns") >= row.at("execution_process_cpu_ns"));
        expect(row.at("placement_observer_wall_ns") >= 0);
        expect(row.at("placement_observer_caller_cpu_ns") >= 0);
        expect(row.at("drain_inclusive_wall_ns") >= row.at("wall_ns"));

        const auto busy = row.at("busy_retries").get<std::int64_t>();
        const auto full = row.at("queue_full_retries").get<std::int64_t>();

        expect(row.at("attempts") == 32 + busy + full);
        checksums.push_back(row.at("checksum"));
      }
      expect(checksums.at(0) == checksums.at(1));
    }
  };

  "fixed pool retains footprint and rotates every buffer"_test = [&] {
    const json rotations = std::vector<int>(16, 2);

    for (int lanes : {1, 2, 4, 8, 16}) {
      for (const char *arm : managed) {
        const auto row =
            batch(test.invoke({arm, "32", "33", "4096", std::to_string(lanes),
                               "--pool", "16"}),
                  lanes);
        expect(row.at("completed_operations") == 32);
        expect(row.at("requested_inflight") == lanes);
        expect(row.at("buffer_pool_size") == 16);
        expect(row.at("combined_buffer_bytes") == 33 * 8 * 16);
        expect(row.at("buffer_operations") == rotations);
        expect(row.at("useful_work_check") == "PASS");
      }
    }
  };

  "pool rotations include partial and nondivisible batches"_test = [&] {
    const json rotations = {3, 3, 3, 2, 2};

    for (int lanes : {1, 3, 4, 5}) {
      for (const char *arm : managed) {
        const auto row =
            batch(test.invoke({arm, "13", "33", "4096", std::to_string(lanes),
                               "--pool", "5"}),
                  lanes);
        expect(row.at("completed_operations") == 13);
        expect(row.at("successful_completions") == 13);
        expect(row.at("buffer_pool_size") == 5);
        expect(row.at("buffer_operations") == rotations);
        expect(row.at("useful_work_check") == "PASS");
      }
    }
  };

  "pool requires one explicit batch depth"_test = [&] {
    const auto missing =
        test.invoke({"ts-managed", "13", "33", "4096", "--pool", "5"});
    expect(eq(missing.exit_code, 1));
    expect(missing.diagnostic == "--pool requires an INFLIGHT argument\n");

    const auto duplicate = test.invoke(
        {"ts-managed", "13", "33", "4096", "3", "--pool", "5", "--pool", "5"});
    expect(eq(duplicate.exit_code, 1));
    expect(duplicate.diagnostic == "unexpected command argument\n");
  };

  "partial batches leave unused lanes within the limit"_test = [&] {
    for (int count : {3, 35}) {
      std::vector<json> checksums;

      for (const char *arm : managed) {
        const auto row = batch(
            test.invoke({arm, std::to_string(count), "4097", "4096", "16"}),
            16);
        expect(row.at("completed_operations") == count);
        expect(row.at("successful_completions") == count);
        expect(row.at("combined_buffer_bytes") == 4097 * 8 * 16);
        expect(row.at("max_unreaped") <= 16);
        checksums.push_back(row.at("checksum"));
      }
      expect(checksums.at(0) == checksums.at(1));
    }
  };

  "cache protocols preserve useful work"_test = [&] {
    const auto warm =
        test.invoke({"direct-segmented", "3", "33", "8", "--cache", "warm"})
            .receipt(0);
    const auto cold =
        test.invoke({"direct-segmented", "3", "33", "8", "--cache", "cold"})
            .receipt(0);
    expect(warm.at("cache_protocol") == "warm");
    expect(cold.at("cache_protocol") == "cold");
    expect(warm.at("checksum") == cold.at("checksum"));
    expect(cold.at("cache_prime_sum") == 0);
    expect(warm.at("cache_prime_sum") > 0);
  };

  "batch cache protocols keep managed routes matched"_test = [&] {
    for (const char *protocol : {"warm", "cold"}) {
      std::vector<json> rows;

      for (const char *arm : managed) {
        const auto row = batch(
            test.invoke({arm, "7", "33", "4096", "4", "--cache", protocol}), 4);
        expect(row.at("cache_protocol") == protocol);
        rows.push_back(row);
      }
      expect(rows.at(0).at("checksum") == rows.at(1).at("checksum"));
      expect(rows.at(0).at("cache_prime_sum") ==
             rows.at(1).at("cache_prime_sum"));
    }
  };

  "opt-in phase samples preserve ordering and unsupported fields"_test = [&] {
    for (const char *arm : managed) {
      const auto result =
          test.invoke({arm, "7", "33", "4096", "4", "--diagnostic"});
      expect(result.exit_code == 0 || result.exit_code == 1) << fatal;

      const auto row = result.receipt(result.exit_code);

      expect(row.at("mode") == "diagnostic");
      if (result.exit_code == 1)
        expect(row.at("invalid_reason") == "requested_overlap_not_proven");

      expect(row.at("observed_overlap_lower_bound") <= 4);

      const auto &samples = row.at("phase_samples");

      expect(eq(samples.size(), std::size_t{7}));

      for (const auto &sample : samples) {
        expect(sample.at("first_attempt_ns") <= sample.at("submit_ns"));
        expect(sample.at("submit_ns") <= sample.at("completion_ns"));
        expect(sample.at("submit_ns") <= sample.at("start_return_ns"));
        expect(sample.at("completion_ns") <= sample.at("wait_return_ns"));
        expect(sample.at("completion_tid") > 0);
        expect(sample.at("completion_cpu") ==
               row.at("placement").at("expected_cpu"));
      }

      const auto &unsupported = row.at("unsupported_counters");
      const bool missing = row.at("runtime_counters").is_null();
      const json phases = missing
                              ? json{"queue_residence", "lease", "kernel"}
                              : json{"complete_queue_residence",
                                     "complete_lease_duration", "kernel_total"};
      expect(row.at("unsupported_phases") == phases);
      expect((std::ranges::find(unsupported, "segments") !=
              unsupported.end()) == missing);
      expect(row.at("retry_trace_overflow") == false);

      const auto busy = row.at("busy_retries").get<std::size_t>();
      const auto full = row.at("queue_full_retries").get<std::size_t>();

      expect(eq(row.at("retry_phase_samples").size(), busy + full));
    }
  };

  "primary run has no phase samples"_test = [&] {
    const auto row =
        batch(test.invoke({"ts-managed", "3", "33", "4096", "2"}), 2);
    expect(row.at("mode") == "primary");
    expect(row.at("instrumentation") == "completion-accounting");
    expect(!row.contains("phase_samples"));
  };

  return cfg<override>.run();
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';

  return 1;
}
