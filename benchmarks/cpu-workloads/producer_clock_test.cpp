#include <boost/ut.hpp>

#include "producer_clock.hpp"
#include "producer_diag.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <iostream>
#include <limits>
#include <system_error>

int main() try {
  using namespace boost::ut;
  using producer_clock::bracket;
  using producer_clock::deadline;
  using producer_diag::sleep_absolute;

  "deadline translates future, past and zero targets"_test = [] {
    expect(deadline({100, 110, 200}, 250) == bracket{150, 160});
    expect(deadline({100, 110, 200}, 190) == bracket{90, 100});
    expect(deadline({0, 0, 0}, 0) == bracket{0, 0});
  };

  "deadline rejects invalid observations"_test = [] {
    expect(!deadline({-1, -1, 200}, 250));
    expect(!deadline({110, 100, 200}, 250));
  };

  "deadline rejects overflow when translating targets"_test = [] {
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    constexpr auto min = std::numeric_limits<std::int64_t>::min();
    expect(!deadline({200, 210, 100}, max));
    expect(!deadline({100, 110, max}, min));
  };

  "absolute sleep retries the same target after interruption"_test = [] {
    int calls{};
    sleep_absolute(timespec{7, 11}, [&calls](timespec target) {
      expect(eq(target.tv_sec, 7));
      expect(eq(target.tv_nsec, 11));

      return ++calls == 1 ? EINTR : 0;
    });
    expect(eq(calls, 2));
  };

  "absolute sleep reports permanent timer errors"_test = [] {
    expect(throws<std::system_error>([] {
      sleep_absolute(timespec{9, 13}, [](timespec) { return EINVAL; });
    }));
  };

  "capture requires ordered timestamps and a valid observation"_test = [] {
    const auto status = ::setenv("SCHED_FLOW_PRODUCER_DIAG", "1", 1);

    expect(eq(status, 0)) << fatal;

    producer_diag::capture capture(1);
    capture.tid = 1;
    capture.start = {10, 11, 20};
    capture.finish = {50, 51, 60};
    capture.count = 1;

    auto &item = capture.rows[0];
    item.planned = 5;
    item.begin = 12;
    item.prepared = 13;
    item.conversion = {14, 15, 24};
    item.target_steady = 25;
    item.wait_return = 30;
    item.submit_before = 31;
    item.submit_after = 32;
    item.entry = 33;
    item.returned = 34;
    item.end = 35;
    item.attempted = true;
    expect(producer_diag::valid(capture));

    item.returned = 31;
    expect(!producer_diag::valid(capture));

    item.returned = 34;
    item.conversion.mono_before = -1;
    expect(!producer_diag::valid(capture));
  };

  return cfg<override>.run();
} catch (const std::exception &error) {
  std::cerr << "producer clock test failed: " << error.what() << '\n';

  return EXIT_FAILURE;
}
