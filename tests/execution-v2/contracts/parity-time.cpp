#include "bounded-support.hpp"
#include <chrono>
#include <string_view>

namespace {
using namespace test_support;
using namespace std::chrono_literals;
struct receiver {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value(int n) && noexcept { *result = n; }
  void set_error(auto &&) && noexcept { *result = -1; }
  void set_stopped() && noexcept { *result = -2; }
};
struct clock_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  completion_gate *ticks;
  std::chrono::milliseconds *current, *duration;
  bool operator==(const clock_scheduler &) const noexcept = default;
  auto schedule() const noexcept { return gated_process{ticks, nullptr, true}; }
  auto schedule_after(std::chrono::milliseconds d) const noexcept {
    *duration = d;
    return schedule();
  }
  auto now() const noexcept {
    return std::chrono::time_point<std::chrono::steady_clock,
                                   std::chrono::milliseconds>(*current);
  }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
};
bool rate() {
  completion_gate ticks;

  auto now = 0ms, wait = 0ms;
  clock_scheduler scheduler{&ticks, &now, &wait};

  ex::rate_quota quota(4ms, 2);

  int calls{};

  observation a, b, c;

  std::stop_source stop;

  auto make = [&] {
    auto next = ex::rate_limit(scheduler, quota, [&] {
      ++calls;
      return inline_next<int>{{}};
    });

    return ex::bounded_consume<int>(
        std::move(next), [](int &, std::size_t) { return inline_process{}; },
        1);
  };
  auto first = ex::connect(make(), sink{&a, {}});
  auto second = ex::connect(make(), sink{&b, {}});
  auto third = ex::connect(make(), sink{&c, stop.get_token()});

  ex::start(first);
  ex::start(second);
  ex::start(third);

  if (calls != 2 || ticks.pending() != 1 || wait != 4ms)
    return false;

  stop.request_stop();

  now += wait;

  return ticks.complete_one() && calls == 2 &&
         c.outcome == observation::kind::stopped;
}
bool attempts(int limit, bool safe) {
  int calls{}, result{};

  completion_gate ticks;
  auto work = ex::retry<int>(
      limit,
      [&] {
        return ex::then(ex::just(), [&] {
          if (++calls < 3)
            throw 19;

          return 42;
        });
      },
      [safe](const std::exception_ptr &) { return safe; },
      [&](std::size_t next) {
        if (next != std::size_t(calls))
          std::terminate();

        return gated_process{&ticks, nullptr};
      });
  auto op = ex::connect(std::move(work), receiver{&result});

  if (calls)
    return false;

  ex::start(op);

  while (ticks.complete_one()) {
  }

  return calls == (safe ? std::min(3, limit) : 1) &&
         result == (calls == 3 ? 42 : -1);
}
} // namespace
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;

  const std::string_view id(argv[1]);
  if (id == "P2-09")
    return !(attempts(4, true) && attempts(2, true) && attempts(3, false));
  if (id == "P2-10")
    return !rate();

  return 2;
}
