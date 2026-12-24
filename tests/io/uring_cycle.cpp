#include "owner_cycle.hpp"

#include <boost/ut.hpp>

#include <array>
#include <atomic>
#include <latch>
#include <optional>
#include <thread>
#include <vector>

namespace {

using namespace sched_flow::io::uring;
using namespace boost::ut;

void record_value(void *context) noexcept {
  ++*static_cast<unsigned *>(context);
}

void ordered_batches() {
  mailbox commands{3};

  unsigned first_calls = 0;

  unsigned second_calls = 0;

  unsigned third_calls = 0;

  command first{record_value, &first_calls};

  command second{record_value, &second_calls};

  command third{record_value, &third_calls};

  expect(fatal(commands.reserve()));
  expect(fatal(commands.reserve()));
  commands.publish(first);
  commands.publish(second);
  expect(commands.service_one());
  expect(commands.service_one());

  expect(eq(first_calls, 0U));
  expect(eq(second_calls, 0U));

  expect(commands.service_one());

  expect(eq(first_calls, 1U));
  expect(eq(second_calls, 0U));

  expect(fatal(commands.reserve()));
  commands.publish(third);
  commands.seal();
  expect(!commands.reserve());
  expect(!commands.drained());
  expect(commands.service_one());

  expect(eq(second_calls, 1U));
  expect(eq(third_calls, 0U));

  expect(commands.service_one());

  expect(eq(third_calls, 0U));

  expect(commands.service_one());
  expect(eq(third_calls, 1U));
  expect(commands.drained());
}

void publications_do_not_wait_for_reservations() {
  mailbox commands{2};

  std::atomic<bool> reserved{false};

  std::atomic<bool> release_first{false};
  bool worker_reserved = false;

  unsigned first_calls = 0;

  unsigned second_calls = 0;

  command first{record_value, &first_calls};

  command second{record_value, &second_calls};

  std::jthread producer{[&] {
    worker_reserved = commands.reserve();

    reserved.store(true, std::memory_order_release);
    reserved.notify_one();

    release_first.wait(false, std::memory_order_acquire);

    if (worker_reserved) {
      commands.publish(first);
    }
  }};
  reserved.wait(false, std::memory_order_acquire);

  auto const reserved_second = commands.reserve();
  auto const extra_reservation = commands.reserve();
  if (reserved_second) {
    commands.publish(second);
  }

  auto const adopted_second = commands.service_one();
  auto const ran_second = commands.service_one();
  auto const extra_service = commands.service_one();

  auto const ran_second_first = second_calls == 1 && first_calls == 0;

  commands.seal();
  auto const drained_before_release = commands.drained();

  release_first.store(true, std::memory_order_release);
  release_first.notify_one();

  producer.join();

  expect(worker_reserved);
  expect(reserved_second);
  expect(!extra_reservation);
  expect(adopted_second);
  expect(ran_second);
  expect(!extra_service);
  expect(ran_second_first);
  expect(!drained_before_release);
  expect(commands.service_one());
  expect(commands.service_one());
  expect(eq(first_calls, 1U));
  expect(commands.drained());
}

void continuous_work_visits_every_phase() {
  std::vector<phase> phases;

  for (int i = 0; i != 3; ++i) {
    run_cycle({2, 1, 3, 1, 2, 4, 1}, [&](phase current) {
      phases.push_back(current);

      return true;
    });
  }

  constexpr std::array turn{
      phase::control,   phase::control,   phase::commands,  phase::cq,
      phase::cq,        phase::cq,        phase::deadlines, phase::returns,
      phase::returns,   phase::admission, phase::admission, phase::admission,
      phase::admission, phase::submit,    phase::getevents, phase::delivery};

  expect(eq(phases.size(), 3 * turn.size()));

  for (std::size_t i = 0; i != phases.size(); ++i) {
    expect(phases[i] == turn[i % turn.size()]) << i;
  }
}

void publication_never_disappears_at_park() {
  // The old wake CQE already owns one drain. Insert the new producer's
  // marker and write at every boundary of clear / drain / arm / recheck.
  constexpr unsigned transitions = 4;

  for (unsigned mark = 0; mark <= transitions; ++mark) {
    for (unsigned write = mark; write <= transitions; ++write) {
      park_notification notification;

      bool readable = true;

      bool work_visible = false;

      bool poll = false;

      bool stay_active = false;

      for (unsigned boundary = 0; boundary <= transitions; ++boundary) {
        if (boundary == mark) {
          notification.publish();
        }

        if (boundary == write) {
          readable = true;
        }
        switch (boundary) {
        case 0:
          work_visible = notification.take();

          break;
        case 1:
          readable = false;

          break;
        case 2:
          poll = true;

          break;
        case 3:
          stay_active = notification.take() || work_visible;

          break;
        default:
          break;
        }
      }

      expect(stay_active || (poll && readable)) << mark << write;
      if (!readable) {
        // The drained write cannot spin the owner.
        expect(!notification.take()) << mark << write;
      }
    }
  }
}

void seal_waits_for_an_independent_publisher() {
  publication_gate notifier{1};
  expect(fatal(notifier.try_acquire()));
  notifier.seal();
  expect(!notifier.try_acquire());
  expect(!notifier.drained());
  notifier.release();
  expect(notifier.drained());
}

void concurrent_producers_keep_their_publication_order() {
  struct message {
    unsigned *next;
    unsigned sequence;
    bool *order_error;
  };

  constexpr auto adopt = [](void *context) noexcept {
    const auto &published = *static_cast<const message *>(context);

    *published.order_error |= *published.next != published.sequence;
    ++*published.next;
  };

  constexpr unsigned producers = 4;

  constexpr unsigned per_producer = 256;

  mailbox commands{16};

  std::array<unsigned, producers> next{};
  bool order_error = false;

  std::array<std::array<message, per_producer>, producers> messages{};

  std::array<std::array<std::optional<command>, per_producer>, producers>
      records{};

  std::latch go{1};

  std::array<std::jthread, producers> publishers;

  for (unsigned producer = 0; producer != producers; ++producer) {
    publishers[producer] = std::jthread{[&, producer] {
      go.wait();

      for (unsigned sequence = 0; sequence != per_producer; ++sequence) {
        while (!commands.reserve()) {
          std::this_thread::yield();
        }

        auto &message = messages[producer][sequence];
        message = {&next[producer], sequence, &order_error};
        auto &record = records[producer][sequence].emplace(adopt, &message);

        commands.publish(record);
      }
    }};
  }

  go.count_down();

  unsigned units = 0;

  while (units != 2 * producers * per_producer) {
    if (commands.service_one()) {
      ++units;
    } else {
      std::this_thread::yield();
    }
  }

  for (auto &publisher : publishers) {
    publisher.join();
  }

  commands.seal();
  expect(commands.drained());
  expect(!order_error);

  for (auto adopted : next) {
    expect(eq(adopted, per_producer));
  }
}
} // namespace

int main() {
  "owner adopts and runs commands in ordered batches"_test = &ordered_batches;

  "a publication proceeds while an earlier reservation waits"_test =
      &publications_do_not_wait_for_reservations;
  "continuous work visits every owner phase"_test =
      &continuous_work_visits_every_phase;
  "publication remains visible at each park transition"_test =
      &publication_never_disappears_at_park;
  "the publication gate drains only after the independent publisher releases"_test =
      &seal_waits_for_an_independent_publisher;
  "concurrent producers preserve their publication order"_test =
      &concurrent_producers_keep_their_publication_order;
  return cfg<override>.run();
}
