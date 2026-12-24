#include <boost/ut.hpp>

#include "policy/prefetch.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace sf = sched_flow;
using sf::runtime_detail::prefetch_controller;
using namespace std::chrono_literals;
using reason = sf::runtime_prefetch_reason;

namespace {

using namespace boost::ut;

struct fixture {
  sf::runtime_prefetch_config config{.window = 10ms,
                                     .dwell = 25ms,
                                     .trial_limit = 50ms,
                                     .service_regression = 20us,
                                     .service_improvement = 10us,
                                     .queue_growth = 20us,
                                     .minimum_samples = 3};
  std::chrono::steady_clock::time_point now{};
  prefetch_controller control{config, now};
  sf::runtime_offer_metrics offers;

  struct timings {
    std::chrono::nanoseconds service;
    std::chrono::nanoseconds queue;
  };
  void samples(timings typical) {
    for (auto sample :
         {typical.service, typical.service, typical.service + 1ms})
      control.record(
          {control.epoch(), now, now + 2ms, now + 2ms, sample, typical.queue});
  }
  void advance(std::chrono::nanoseconds elapsed) {
    now += elapsed;
    control.advance(now, offers);
  }
  void window(timings typical) {
    samples(typical);
    advance(10ms);
  }

  auto status() const -> sf::runtime_prefetch_status {
    const auto sample = control.snapshot();

    expect(sample.has_value()) << fatal;

    return *sample;
  }
};

void queue_only() {
  fixture test;
  test.window({30us, 10us});
  test.window({30us, 120us});
  test.window({30us, 120us});
  test.window({30us, 200us});
  auto const result = test.status();

  expect(!result.demand_only);
  expect(eq(result.changes, 0U));
  expect(result.last_decision == reason::service_stable);
  expect(result.service_median == 30us);
  expect(result.queue_median == 200us);
}

void changed_service() {
  fixture test;
  test.window({30us, 10us});
  test.window({50us, 10us});
  expect(!test.control.demand_only());
  test.window({49us, 10us});
  expect(!test.control.demand_only()); // The first increase was transient.
  test.window({60us, 10us});
  expect(!test.control.demand_only());
  test.window({60us, 10us});
  expect(test.control.demand_only());

  auto result = test.status();

  expect(result.trial);
  expect(result.last_change == reason::service_regressed);
  test.window({58us, 10us});
  test.window({58us, 10us});
  expect(test.control.demand_only()); // Evidence cannot shorten the dwell.
  test.window({58us, 10us});
  result = test.status();
  expect(!result.demand_only);
  expect(eq(result.changes, 2U));
  expect(result.last_change == reason::insufficient_improvement);
  test.advance(30ms);
  test.window({60us, 10us});
  expect(!test.control.demand_only()); // Rearm only after healthy service.
  test.window({30us, 10us});
  test.window({60us, 10us});
  test.window({60us, 10us});
  expect(test.control.demand_only());
  test.advance(20ms);
  test.window({40us, 10us});
  result = test.status();
  expect(result.demand_only);
  expect(!result.trial);
  expect(result.last_decision == reason::service_improved);
  ++test.offers.expired;
  test.window({40us, 10us});
  expect(!test.control.demand_only());
  expect(test.status().last_change == reason::expirations_increased);
}

void inconclusive_trial() {
  fixture test;
  test.window({30us, 10us});
  test.window({60us, 10us});
  test.window({60us, 10us});
  expect(test.control.demand_only());

  auto const old_epoch = test.control.epoch() - 1;

  for (int i = 0; i != 3; ++i)
    test.control.record({old_epoch, test.now, test.now, test.now, 1us, 1us});
  test.advance(10ms);
  expect(eq(test.status().samples, 0U));
  expect(test.control.demand_only());
  test.advance(30ms);
  expect(test.control.demand_only());
  test.advance(10ms);
  auto const result = test.status();

  expect(!result.demand_only);
  expect(!result.service_median.has_value());
  expect(result.last_change == reason::insufficient_samples);
}

void guard_regression(reason guard) {
  fixture test;
  test.window({30us, 10us});
  test.window({60us, 10us});
  test.window({60us, 10us});
  expect(test.control.demand_only());
  if (guard == reason::unfinished_age_regressed)
    test.offers.unfinished = sf::runtime_unfinished_offer{7, 100us};
  else if (guard == reason::rejections_increased)
    ++test.offers.rejected;
  test.advance(20ms);
  test.window({20us, guard == reason::queue_regressed ? 100us : 10us});
  expect(!test.control.demand_only());
  expect(test.status().last_change == guard);
}

void window_boundaries() {
  fixture test;
  test.samples({30us, 10us});
  test.advance(10ms - 1ns);
  expect(eq(test.status().windows, 0U));
  test.advance(1ns);
  const auto first_window = test.status();

  expect(eq(first_window.windows, 1U));
  expect(eq(first_window.samples, 3U));
  test.window({60us, 10us});
  test.samples({60us, 10us});
  test.control.record_deadline(test.now, true);
  test.advance(30ms);
  const auto first_gap = test.status();

  expect(eq(first_gap.windows, 5U));
  expect(eq(first_gap.samples, 0U));
  expect(eq(first_gap.deadline_eligible, 0U));
  expect(!test.control.demand_only());

  // Finishing at the exact boundary or consuming later cannot refresh the
  // old window's evidence, even when the policy generation did not change.
  const auto epoch = test.control.epoch();

  for (int i = 0; i != 3; ++i) {
    test.control.record(
        {epoch, test.now - 1ns, test.now, test.now, 60us, 10us});
    test.control.record(
        {epoch, test.now, test.now + 1ns, test.now + 10ms, 60us, 10us});
  }
  test.control.record_deadline(test.now + 10ms, true);
  test.advance(10ms);
  const auto closed_window = test.status();

  expect(eq(closed_window.samples, 0U));
  expect(eq(closed_window.deadline_eligible, 0U));
  test.window({60us, 10us});
  expect(test.status().last_decision == reason::awaiting_confirmation);
  test.window({60us, 10us});
  expect(test.control.demand_only());
  test.samples({10us, 10us});
  test.advance(30ms);
  const auto trial_gap = test.status();

  expect(test.control.demand_only());
  expect(trial_gap.trial);
  expect(eq(trial_gap.samples, 0U));
  test.window({10us, 10us});
  expect(test.status().last_decision == reason::service_improved);
}

void deadline_rates() {
  fixture test;
  test.window({30us, 10us});
  test.window({60us, 10us});
  test.control.record_deadline(test.now, false);
  test.control.record_deadline(test.now, true);
  test.window({60us, 10us});
  const auto reference = test.status();

  expect(eq(reference.deadline_misses, 1U));
  expect(eq(reference.deadline_eligible, 2U));
  expect(reference.trial);
  test.advance(20ms);
  const auto gap = test.status();

  expect(eq(gap.deadline_eligible, 0U));
  expect(gap.trial);

  for (int i = 0; i != 4; ++i)
    test.control.record_deadline(test.now, i == 0);
  test.window({30us, 10us});
  const auto improved = test.status();

  expect(eq(improved.deadline_misses, 1U));
  expect(eq(improved.deadline_eligible, 4U));
  expect(improved.demand_only);
  expect(!improved.trial);
  test.control.record_deadline(test.now, true);
  test.window({30us, 10us});
  const auto regressed = test.status();

  expect(eq(regressed.deadline_misses, 1U));
  expect(eq(regressed.deadline_eligible, 1U));
  expect(!regressed.demand_only);
  expect(regressed.last_change == reason::deadline_rate_increased);

  fixture unknown;
  unknown.window({30us, 10us});
  unknown.window({60us, 10us});
  unknown.window({60us, 10us});
  unknown.advance(20ms);
  unknown.control.record_deadline(unknown.now, true);
  unknown.window({30us, 10us});
  expect(unknown.status().last_change ==
         reason::deadline_miss_without_reference);
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 2) {
    std::fputs("adaptive prefetch requires one scenario\n", stderr);
    std::abort();
  }

  const std::string_view selection{argv[1]};
  if (selection == "guard-regression") {
    "increased queue delay ends the trial"_test = [] {
      guard_regression(reason::queue_regressed);
    };

    "increased unfinished age ends the trial"_test = [] {
      guard_regression(reason::unfinished_age_regressed);
    };

    "increased rejections end the trial"_test = [] {
      guard_regression(reason::rejections_increased);
    };

    return cfg<override>.run();
  }

  struct scenario {
    std::string_view key;
    std::string_view name;
    void (*run)();
  };
  constexpr std::array scenarios{
      scenario{"backlog", "queue growth alone leaves policy stable",
               queue_only},
      scenario{"service", "service evidence controls trial and dwell",
               changed_service},
      scenario{"inconclusive", "stale evidence makes a trial inconclusive",
               inconclusive_trial},
      scenario{"boundaries", "samples and deadlines stay within their window",
               window_boundaries},
      scenario{"deadline-rates", "deadline miss rates require a reference",
               deadline_rates},
  };

  for (const auto &entry : scenarios) {
    if (entry.key == selection) {
      boost::ut::test(entry.name) = entry.run;

      return cfg<override>.run();
    }
  }

  std::fputs("unknown adaptive prefetch scenario\n", stderr);
  std::abort();
}
