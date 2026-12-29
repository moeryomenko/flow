#include "bounded-support.hpp"
#include <array>
#include <boost/ut.hpp>
#include <chrono>
#include <vector>

using namespace boost::ut;
using namespace test_support;
using namespace std::chrono_literals;

template <class S> std::vector<int> collect(S source) {
  std::vector<int> values;
  observation out;
  auto s = ex::bounded_consume(
      std::move(source),
      [&](auto &value, std::size_t) {
        if constexpr (std::same_as<std::decay_t<decltype(value)>, int>) {
          values.push_back(value);
        } else {
          int packed = 0;
          for (int digit : value)
            packed = packed * 10 + digit;
          values.push_back(packed);
        }
        return inline_process{};
      },
      1);
  auto op = ex::connect(std::move(s), sink{&out, {}});
  ex::start(op);
  expect(out.terminals == 1 && out.outcome == observation::kind::value);
  return values;
}

struct manual_clock {
  using scheduler_concept = ex::scheduler_tag;
  completion_gate *ticks;
  bool operator==(const manual_clock &) const noexcept = default;
  auto schedule() const noexcept { return gated_process{ticks, nullptr, true}; }
  auto schedule_after(std::chrono::milliseconds d) const noexcept {
    if (d != 4ms)
      std::terminate();
    return schedule();
  }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
};
struct outcome {
  using receiver_concept = ex::receiver_tag;
  int *result;
  void set_value(int x) && noexcept { *result = x; }
  void set_error(auto &&) && noexcept { *result = -1; }
  void set_stopped() && noexcept { *result = -2; }
};

int main() {
  "filter, take and exclusive take_until own the input"_test = [] {
    int calls = 0;
    auto filtered = ex::filter_each(std::vector{1, 2, 3, 4}, [&](int i) {
      ++calls;
      return i % 2 == 0;
    });
    expect(!calls);
    expect(collect(std::move(filtered)) == std::vector{2, 4});
    expect(collect(ex::take(std::array{1, 2, 3}, 2)) == std::vector{1, 2});
    expect(collect(ex::take(std::vector{4, 5}, 0)).empty());
    expect(collect(ex::take_until(std::vector{1, 2, 3}, [](int i) {
             return i == 2;
           })) == std::vector{1});
  };
  "batch flushes the tail and window drops it by default"_test = [] {
    expect(collect(ex::batch(std::vector{1, 2, 3, 4, 5}, 2)) ==
           std::vector{12, 34, 5});
    expect(collect(ex::window(std::vector{1, 2, 3, 4}, 3)) ==
           std::vector{123, 234});
    expect(throws<std::invalid_argument>(
        [] { (void)ex::window(std::vector{1}, 2, 0); }));
  };
  "retry is lazy and counts total attempts"_test = [] {
    for (int succeeds : {2, 5}) {
      int calls = 0, result = 0;
      auto work = ex::retry<3>([&] {
        return ex::then(ex::just(), [&] {
          if (++calls < succeeds)
            throw std::runtime_error("attempt");
          return 42;
        });
      });
      auto op = ex::connect(std::move(work), outcome{&result});
      expect(!calls);
      ex::start(op);
      expect(calls == (succeeds == 2 ? 2 : 3));
      expect(result == (succeeds == 2 ? 42 : -1));
    }
  };
  "fixed-delay admission waits even for EOF"_test = [] {
    completion_gate ticks;
    int pulls = 0;
    observation out;
    auto factory = ex::rate_limit(manual_clock{&ticks}, 4ms, [&] {
      std::optional<int> item;
      if (++pulls == 1)
        item = 1;
      return inline_next<int>{item};
    });
    auto s = ex::bounded_consume<int>(
        std::move(factory), [](int &, std::size_t) { return inline_process{}; },
        2);
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(pulls == 0 && ticks.pending() == 1u);
    expect(ticks.complete_one());
    expect(pulls == 1 && ticks.pending() == 1u);
    expect(ticks.complete_one());
    expect(out.report.completed == 1u && pulls == 2);
  };
}
