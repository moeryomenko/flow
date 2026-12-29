#include "bounded-support.hpp"
#include <array>
#include <boost/ut.hpp>

using namespace boost::ut;
using namespace test_support;

auto finite_items(int &n, int end) {
  return [&n, end] {
    std::optional<int> item;
    if (n < end)
      item = n++;
    return inline_next<int>{item};
  };
}

inline constexpr auto weight = [](const int &) noexcept { return 1u; };
inline constexpr auto immediate = [](int &, std::size_t) {
  return inline_process{};
};

int main() {
  "buffer prefetches up to capacity while one delivery waits"_test = [] {
    int pulls = 0, delivered = 0;
    completion_gate gate;
    observation out;
    auto s = ex::buffer(
        ex::from_next<int>(finite_items(pulls, 5)),
        [&](int &item, std::size_t i) {
          if (item != delivered || i != std::size_t(delivered))
            std::terminate();
          ++delivered;
          return gated_process{&gate, nullptr};
        },
        3);
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(pulls == 3 && delivered == 1 && gate.pending() == 1u);
    expect(gate.complete_one());
    expect(pulls == 4 && delivered == 2 && gate.pending() == 1u);
    while (gate.complete_one()) {
    }
    expect(delivered == 5 && out.report.peak_occupied == 3u &&
           out.terminals == 1);
  };

  "stop between shared grant and scheduler completion suppresses next"_test =
      [] {
        struct gate_scheduler {
          using scheduler_concept [[maybe_unused]] = ex::scheduler_tag;
          completion_gate *gate;
          bool operator==(const gate_scheduler &) const noexcept = default;
          auto schedule() const noexcept {
            return gated_process{gate, nullptr, false};
          }
          auto query(ex::get_forward_progress_guarantee_t) const noexcept {
            return ex::forward_progress_guarantee::weakly_parallel;
          }
        };
        int pulls = 0;
        std::stop_source stop;
        completion_gate gate;
        observation out;
        ex::async_semaphore quota(1);
        auto src = ex::admit_with(
            quota, ex::admit_on(gate_scheduler{&gate}, finite_items(pulls, 1)));
        auto s = ex::bounded_consume<int>(std::move(src), immediate, 1);
        auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
        ex::start(op);
        expect(pulls == 0 && !quota.try_acquire() && gate.pending() == 1u);
        stop.request_stop();
        expect(gate.complete_one());
        expect(!pulls && out.outcome == observation::kind::stopped &&
               bool(quota.try_acquire()));
      };

  "reverse retirement selects exactly one ordered async commit"_test = [] {
    int n = 0;
    observation out;
    std::array<completion_gate, 3> work, publish;
    std::array<int, 3> seen{};
    std::size_t started = 0;
    auto s = ex::bounded_consume<int>(
        finite_items(n, 3),
        [&](int &item, std::size_t i) {
          item += 10;
          return gated_process{&work[i], nullptr};
        },
        ex::consumption_limits{3, 3, 1, 2}, weight,
        ex::async_commit([&](int &item, std::size_t i) {
          seen.at(started++) = item;
          return gated_process{&publish[i], nullptr};
        }));
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(n == 3);
    expect(work[2].complete_one() && work[1].complete_one());
    expect(started == 0u);
    expect(work[0].complete_one());
    for (std::size_t i = 0; i != 3; ++i) {
      expect(started == i + 1 && publish[i].pending() == 1u && !out.terminals);
      expect(publish[i].complete_one());
    }
    expect(seen == std::array{10, 11, 12});
    expect(out.terminals == 1 && out.report.completed == 3u &&
           out.report.next_starts == 4u);
  };

  "commit setup failure, child error and cancellation drain the window"_test =
      [] {
        for (int mode : {0, 1, 2}) {
          int n = 0, calls = 0;
          observation out;
          completion_gate gate;
          std::stop_source stop;
          auto s = ex::bounded_consume<int>(
              finite_items(n, 4), immediate, ex::consumption_limits{2, 2, 1, 1},
              weight, ex::async_commit([&](int &, std::size_t) {
                ++calls;
                if (mode == 0)
                  throw std::runtime_error("commit setup");
                return gated_process{&gate, nullptr, true};
              }));
          auto op = ex::connect(std::move(s), sink{&out, stop.get_token()});
          ex::start(op);
          if (mode) {
            expect(!out.terminals && n == 2);
            if (mode == 2)
              stop.request_stop();
            expect(gate.complete_one(mode == 1));
          }
          expect(out.terminals == 1 && calls == 1);
          if (mode == 2)
            expect(out.outcome == observation::kind::stopped);
          else
            expect(out.failure && out.failure->index == 0u &&
                   out.failure->phase ==
                       (mode ? ex::consumption_phase::commit
                             : ex::consumption_phase::commit_setup));
        }
      };

  "retained commit holds the permit after set_value"_test = [] {
    int n = 0;
    observation out;
    ex::async_semaphore quota(1);
    flow::native_detail::detail::child_retirement *hold{};
    auto s = ex::bounded_consume<int>(
        ex::admit_with(quota, finite_items(n, 1)), immediate,
        ex::consumption_limits{1, 1, 1, 0}, weight,
        ex::async_commit([&](int &, std::size_t) {
          return ex::then(ex::read_env([&](const auto &env) noexcept {
                            hold = &env.query(ex::detail::retirement_query{});
                            hold->retain();
                            return 0;
                          }),
                          [](int) noexcept {});
        }));
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(hold && !quota.try_acquire() && !out.terminals);
    if (hold)
      hold->release();
    expect(out.terminals == 1 && out.report.completed == 1u &&
           bool(quota.try_acquire()));
  };

  "long synchronous publication is iterative"_test = [] {
    int n = 0;
    observation out;
    auto s = ex::bounded_consume<int>(finite_items(n, 100000), immediate,
                                      ex::consumption_limits{8, 8, 1, 7},
                                      weight, ex::async_commit(immediate));
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(out.terminals == 1 && out.report.completed == 100000u);
  };
}
