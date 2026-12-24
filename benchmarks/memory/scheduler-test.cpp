#include "child_process.hpp"

#include <boost/ut.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
namespace process = flow::bench::profiling;
using nlohmann::json;
using namespace std::chrono_literals;

class scheduler_fixture {
public:
  explicit scheduler_fixture(std::string binary)
      : binary_(std::move(binary)),
        output_(fs::current_path() /
                ("scheduler-test-" + std::to_string(getpid()))) {
    if (!fs::create_directory(output_)) {
      throw std::runtime_error("cannot create scheduler test directory");
    }
  }
  scheduler_fixture(const scheduler_fixture &) = delete;
  scheduler_fixture &operator=(const scheduler_fixture &) = delete;
  ~scheduler_fixture() {
    std::error_code ignored;
    fs::remove_all(output_, ignored);
  }

  int run(std::initializer_list<std::string_view> arguments) const {
    std::vector<std::string> argv{binary_};

    for (const auto argument : arguments) {
      argv.emplace_back(argument);
    }

    const auto diagnostics = output_ / "err";
    auto child =
        process::child_process::launch(argv, output_ / "out", diagnostics);
    if (!child) {
      throw std::runtime_error(child.error());
    }

    const auto status =
        child->wait_until(std::chrono::steady_clock::now() + 10s,
                          []() noexcept { return false; });
    if (!status || status->signal != 0) {
      throw std::runtime_error(status ? "scheduler terminated by signal"
                                      : status.error());
    }

    if (!status->success()) {
      std::ifstream input(diagnostics);
      if (input.peek() != std::char_traits<char>::eof()) {
        std::cerr << input.rdbuf();
      }
    }

    return status->exit_code;
  }

  [[nodiscard]] std::vector<json> records() const {
    std::ifstream input(output_ / "out");
    if (!input) {
      throw std::runtime_error("cannot read scheduler output");
    }

    std::vector<json> result;

    for (std::string line; std::getline(input, line);) {
      result.push_back(json::parse(line));
    }

    if (input.bad()) {
      throw std::runtime_error("cannot read scheduler output");
    }

    return result;
  }

private:
  std::string binary_;
  fs::path output_;
};
} // namespace

int main(int argc, char **argv) try {
  if (argc != 2) {
    return 2;
  }
  using namespace boost::ut;
  scheduler_fixture fixture{argv[1]};

  "installed scheduler reports both allocator traces"_test = [&] {
    for (const auto mode : {"system", "fixed"}) {
      expect(eq(fixture.run({"open-loop", mode, "2", "40", "100", "1000"}), 0))
          << mode << fatal;
      const auto records = fixture.records();

      expect(eq(records.size(), std::size_t{41})) << mode << fatal;

      const auto &summary = records.front();

      expect(summary.at("mode") == mode);
      expect(eq(summary.at("offers").get<int>(), 40));
      expect(!summary.at("timed_out").get<bool>()) << mode;

      for (std::size_t i = 0; i < 40; ++i) {
        const auto &offer = records.at(i + 1);

        expect(eq(offer.at("index").get<std::size_t>(), i));
        expect(offer.at("scheduler") == (i % 2 == 0 ? "ts" : "ves"));

        const auto scheduled = offer.at("scheduled_ns").get<std::int64_t>();
        const auto attempt = offer.at("attempt_ns").get<std::int64_t>();
        const auto completion = offer.at("completion_ns").get<std::int64_t>();

        expect(eq(scheduled, static_cast<std::int64_t>(i) * 100000));
        expect(scheduled <= attempt);
        expect(attempt <= completion);

        const auto outcome = offer.at("outcome").get<std::string>();

        expect(outcome == "value" || outcome == "busy" || outcome == "full" ||
               outcome == "stopped");
      }
      expect(eq(fixture.run({mode, "2", "10"}), 0)) << mode;
    }
  };

  "installed scheduler rejects out-of-range open-loop geometry"_test = [&] {
    expect(
        eq(fixture.run({"open-loop", "system", "2", "10001", "1", "100"}), 2));
    expect(eq(fixture.run({"open-loop", "system", "2", "2", "0", "100"}), 2));
    expect(
        eq(fixture.run({"open-loop", "system", "2", "10000", "100000", "100"}),
           2));
  };

  "installed scheduler reports warmup and measurement windows"_test = [&] {
    for (const auto mode : {"system", "fixed"}) {
      expect(eq(
          fixture.run({"open-loop", mode, "2", "4", "1000", "1000", "1", "3"}),
          0))
          << mode << fatal;
      const auto records = fixture.records();

      expect(eq(records.size(), std::size_t{5})) << mode << fatal;
      expect(eq(records.front().at("warmup_ms").get<int>(), 1));
      expect(eq(records.front().at("measurement_ms").get<int>(), 3));
    }
  };

  "installed scheduler rejects invalid and overflowing phase windows"_test =
      [&] {
        for (const auto measurement : {"4", "0", "4294967296"}) {
          expect(eq(fixture.run({"open-loop", "system", "2", "4", "1000",
                                 "1000", "1", measurement}),
                    2))
              << measurement;
        }
        expect(eq(fixture.run({"open-loop", "system", "2", "4", "1000", "1000",
                               "4294967295", "3"}),
                  2));
      };
  return cfg<override>.run();
} catch (const std::exception &error) {
  std::cerr << "scheduler smoke: " << error.what() << '\n';

  return 1;
}
