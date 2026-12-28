#include "bounded-support.hpp"
#include <array>
#include <barrier>
#include <boost/ut.hpp>
#include <limits>
#include <thread>

using namespace boost::ut;
using namespace test_support;

auto finite(int &n, int end) {
  return [&n, end] {
    std::optional<int> item;
    if (n != end)
      item = n++;
    return inline_next<int>{item};
  };
}

struct manual_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  completion_gate *gate;
  bool operator==(const manual_scheduler &) const noexcept = default;
  auto schedule() const noexcept { return gated_process{gate, nullptr, false}; }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
};

int main() {
  "two pumps share a permit until the last retained borrow retires"_test = [] {
    ex::async_semaphore quota(1);
    observation a, b;
    int first = 0, second = 0;
    flow::native_detail::detail::child_retirement *hold{};
    auto process = [&](int &, std::size_t) {
      return ex::then(ex::read_env([&](const auto &env) noexcept {
                        hold = &env.query(ex::detail::retirement_query{});
                        hold->retain();
                        return 0;
                      }),
                      [](int) noexcept {});
    };
    auto make = [&](int &n) {
      return ex::bounded_consume<int>(ex::admit_with(quota, finite(n, 1)),
                                      process, 1);
    };
    auto one = ex::connect(make(first), sink{&a, {}});
    auto two = ex::connect(make(second), sink{&b, {}});
    ex::start(one);
    ex::start(two);
    expect(first == 1 && second == 0 && !quota.try_acquire());
    hold->release();
    expect(second == 1 && !a.terminals && !b.terminals && !quota.try_acquire());
    hold->release();
    expect(a.report.completed == 1u && b.report.completed == 1u);
    expect(a.terminals == 1 && b.terminals == 1 && bool(quota.try_acquire()));
  };
  "stop cancels a queued admission without touching the factory"_test = [] {
    ex::async_semaphore quota(1);
    auto closed = quota.try_acquire();
    std::stop_source stop;
    observation out;
    int n = 0;
    auto op =
        ex::connect(ex::bounded_consume<int>(
                        ex::admit_with(quota, finite(n, 1)),
                        [](int &, std::size_t) { return inline_process{}; }, 2),
                    sink{&out, stop.get_token()});
    ex::start(op);
    stop.request_stop();
    closed.reset();
    expect(n == 0 && out.terminals == 1 &&
           out.outcome == observation::kind::stopped);
    expect(bool(quota.try_acquire()));
  };
  "zero weight allows a full reservation and stop inside commit closes admission"_test =
      [] {
        for (bool cancel : {false, true}) {
          std::stop_source stop;
          observation out;
          int n = 0, commits = 0;
          constexpr auto big = std::numeric_limits<std::size_t>::max();
          auto s = ex::bounded_consume<int>(
              finite(n, 9), [](int &, std::size_t) { return inline_process{}; },
              ex::consumption_limits{3, big, big, 0},
              [](const int &) noexcept { return 0u; },
              [&](int &item, std::size_t index) noexcept {
                if (index != std::size_t(commits) || item != commits)
                  std::terminate();
                ++commits;
                if (cancel)
                  stop.request_stop();
              });
          auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
          ex::start(op);
          expect(out.terminals == 1 && n == commits &&
                 commits == (cancel ? 1 : 9));
          expect(cancel ? out.outcome == observation::kind::stopped
                        : out.report.peak_occupied == 1u);
        }
      };
  "throwing process setup drains the measured charge and permit"_test = [] {
    ex::async_semaphore quota(1);
    int n = 0;
    observation out;
    auto s = ex::bounded_consume<int>(
        ex::admit_with(quota, finite(n, 2)),
        [](int &, std::size_t) -> inline_process { throw 42; },
        ex::consumption_limits{2, 4, 4},
        [](const int &) noexcept { return 1u; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(n == 1 && out.terminals == 1 && out.failure &&
           out.failure->phase == ex::consumption_phase::process_setup &&
           bool(quota.try_acquire()));
  };
  "two completion threads elect one driver for ordered commit"_test = [] {
    observation out;
    int n = 0;
    completion_gate a, b;
    std::array<int, 2> result{};
    std::size_t count = 0;
    auto work = [&](int &, std::size_t i) {
      return gated_process{i ? &b : &a, nullptr, true};
    };
    auto s = ex::bounded_consume<int>(
        finite(n, 2), work, ex::consumption_limits{2, 8, 4, 1},
        [](const int &) noexcept { return 4u; },
        [&](int &item, std::size_t) noexcept { result[count++] = item; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    std::barrier start(3);
    std::jthread x([&] {
      start.arrive_and_wait();
      a.complete_one();
    });
    std::jthread y([&] {
      start.arrive_and_wait();
      b.complete_one();
    });
    start.arrive_and_wait();
    x.join();
    y.join();
    expect(count == 2u && result == std::array{0, 1});
    expect(out.terminals == 1 && out.report.completed == 2u);
  };
  "admission waits for the scheduler and propagates failure or stop"_test = [] {
    for (int mode : {0, 1, 2}) {
      completion_gate gate;
      std::stop_source stop;
      int n = 0;
      observation out;
      auto source = ex::admit_on(manual_scheduler{&gate}, finite(n, 1));
      auto s = ex::bounded_consume<int>(
          std::move(source),
          [](int &, std::size_t) { return inline_process{}; }, 2);
      auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
      ex::start(op);
      expect(n == 0 && gate.pending() == 1u);
      if (mode == 2)
        stop.request_stop();
      expect(gate.complete_one(mode == 1));
      if (!mode) {
        expect(n == 1 && out.terminals == 0 && gate.pending() == 1u);
        expect(gate.complete_one());
        expect(out.report.completed == 1u);
      } else {
        expect(n == 0);
        expect(out.outcome == (mode == 1 ? observation::kind::error
                                         : observation::kind::stopped));
      }
      expect(out.terminals == 1);
    }
  };
  "reserve before pull and release unused bytes"_test = [] {
    int n = 0;
    observation out;
    completion_gate gate;
    auto work = [&](int &, std::size_t) {
      return gated_process{&gate, nullptr};
    };
    auto s = ex::bounded_consume<int>(
        finite(n, 6), work, ex::consumption_limits{6, 10, 6},
        [](const int &) noexcept { return std::size_t{2}; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(n == 3 && gate.pending() == 3u);
    expect(gate.complete_one());
    expect(n == 4 && gate.pending() == 3u);
    while (gate.complete_one()) {
    }
    expect(out.report.completed == 6u && out.terminals == 1);
  };
  "oversize is an indexed setup error before process"_test = [] {
    observation out;
    int n = 0, calls = 0;
    auto work = [&](int &, std::size_t) {
      ++calls;
      return inline_process{};
    };
    auto s = ex::bounded_consume<int>(
        finite(n, 3), work, ex::consumption_limits{3, 8, 4},
        [](const int &) noexcept { return std::size_t{5}; });
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(n == 1 && calls == 0 && out.terminals == 1);
    expect(out.failure &&
           out.failure->phase == ex::consumption_phase::process_setup &&
           out.failure->index == 0u);
  };
  "ordered commit is after retirement and a gap bounds admission"_test = [] {
    for (int mode : {0, 1, 2}) {
      observation out;
      int n = 0;
      std::array<completion_gate, 4> gates;
      std::array<int, 4> values{};
      std::size_t committed = 0;
      std::atomic<int> retired{};
      std::stop_source stop;
      auto work = [&](int &item, std::size_t i) {
        item += 10;
        return gated_process{&gates[i], &retired, true};
      };
      auto commit = [&](int &item, std::size_t i) noexcept {
        if (i != committed || retired.load() < static_cast<int>(i + 1))
          std::terminate();
        values[committed++] = item;
      };
      auto s = ex::bounded_consume<int>(
          finite(n, 4), work, ex::consumption_limits{4, 16, 4, 1},
          [](const int &) noexcept { return 4u; }, commit);
      auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
      ex::start(op);
      expect(n == 2);
      expect(gates[1].complete_one());
      expect(n == 2 && committed == 0u && retired == 1);
      if (mode == 2)
        stop.request_stop();
      expect(gates[0].complete_one(mode == 1));
      if (!mode) {
        expect(committed == 2u && n == 4);
        expect(gates[3].complete_one());
        expect(gates[2].complete_one());
        expect(committed == 4u && values == std::array{10, 11, 12, 13});
        expect(out.report.completed == 4u);
      } else {
        expect(committed == 0u && n == 2);
        expect(out.outcome == (mode == 1 ? observation::kind::error
                                         : observation::kind::stopped));
      }
      expect(out.terminals == 1);
    }
  };
  "checked slots are exclusive until control destruction"_test = [] {
    int n = 0;
    observation out;
    auto make = [&](ex::consumption_storage *storage) {
      ex::consumption_limits limits{2};
      limits.storage = storage;
      return ex::bounded_consume<int>(
          finite(n, 2), [](int &, std::size_t) { return inline_process{}; },
          limits);
    };
    const auto layout = make(nullptr).slot_requirements<sink>();
    std::vector<std::byte> bytes(layout.bytes + layout.alignment);
    void *base = bytes.data();
    auto space = bytes.size();
    std::align(layout.alignment, layout.bytes, base, space);
    auto *p = static_cast<std::byte *>(base);
    ex::consumption_storage small({p, layout.bytes - 1});
    ex::consumption_storage exact({p, layout.bytes});
    expect(throws<std::length_error>(
        [&] { (void)ex::connect(make(&small), sink{&out, {}}); }));
    if (layout.alignment > 1) {
      ex::consumption_storage bad({p + 1, layout.bytes});
      expect(throws<std::length_error>(
          [&] { (void)ex::connect(make(&bad), sink{&out, {}}); }));
    }
    {
      auto op = ex::connect(make(&exact), sink{&out, {}});
      expect(exact.busy() && n == 0);
      expect(throws<std::logic_error>(
          [&] { (void)ex::connect(make(&exact), sink{&out, {}}); }));
      ex::start(op);
      expect(exact.busy() && out.terminals == 1 && n == 2);
    }
    expect(!exact.busy());
    using Op = decltype(ex::connect(make(&exact), sink{&out, {}}));
    std::optional<Op> owner;
    out.owner = &owner;
    out.destroy_owner = [](void *p) noexcept {
      static_cast<std::optional<Op> *>(p)->reset();
    };
    owner.emplace(ex::connect(make(&exact), sink{&out, {}}));
    ex::start(*owner);
    expect(!owner && !exact.busy() && out.terminals == 2);
  };
  "scheduling defers even factory invocation"_test = [] {
    int n = 0;
    observation out;
    auto source = ex::admit_on(ex::inline_scheduler{}, finite(n, 3));
    auto s = ex::bounded_consume<int>(
        std::move(source), [](int &, std::size_t) { return inline_process{}; },
        2);
    auto op = ex::connect(std::move(s), sink{&out, {}});
    expect(n == 0);
    ex::start(op);
    expect(n == 3 && out.report.next_starts == 4u && out.terminals == 1);
  };
}
