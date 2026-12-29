#include "bounded-support.hpp"
#include <boost/ut.hpp>
#include <thread>

namespace {
using namespace test_support;
using namespace boost::ut;
struct delayed {
  using receiver_concept = ex::receiver_tag;
  completion_gate *gate;
  std::atomic<int> *retired;
  std::stop_token token;
  int *terminal;
  auto get_env() const noexcept { return root_environment(token); }
  auto set_next(auto) { return gated_process{gate, retired, true}; }
  void set_value() && noexcept { *terminal += 1; }
  void set_stopped() && noexcept { *terminal += 2; }
  void set_error(auto &&) && noexcept { *terminal += 4; }
};
void run(bool cancel, bool error) {
  completion_gate gate;
  std::atomic<int> retired{};
  int calls{}, terminal{};
  std::stop_source stop;
  auto seq = ex::flat_map(
      ex::iterate(std::vector{1, 2}),
      [&](int x) {
        ++calls;
        return ex::sequence_one(ex::just(x));
      },
      4);
  auto op = ex::subscribe(
      std::move(seq), delayed{&gate, &retired, stop.get_token(), &terminal});
  expect(calls == 0);
  ex::start(op);
  expect(calls == 1 && gate.pending() == 1 && terminal == 0);
  if (cancel)
    stop.request_stop();
  expect(retired == 0 && terminal == 0);
  bool completed{};
  std::jthread worker([&] { completed = gate.complete_one(error); });
  worker.join();
  expect(completed && retired == 1);
  if (!cancel && !error) {
    expect(calls == 2 && gate.pending() == 1 && terminal == 0);
    expect(gate.complete_one());
    expect(retired == 2 && terminal == 1);
  } else {
    expect(calls == 1 && terminal == (error ? 4 : 2));
  }
  expect(gate.pending() == 0);
}
struct gated_child {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<>;
  completion_gate *gate;
  std::atomic<int> *retired;
  template <class R> auto subscribe(R r) && {
    return ex::connect(gated_process{gate, retired, true}, std::move(r));
  }
};
struct multi {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class>
  using item_types_for = ex::item_types<decltype(ex::just(gated_child{}))>;
  gated_child child;
  template <class R> auto subscribe(R r) && {
    auto issue = [&] { return ex::set_next(r, ex::just(child)); };
    auto items = ex::when_all(issue(), issue(), issue(), issue());
    return ex::connect(std::move(items), std::move(r));
  }
};
struct multi_sink {
  using receiver_concept = ex::receiver_tag;
  std::stop_token token;
  std::atomic<int> *terminal;
  auto get_env() const noexcept { return root_environment(token); }
  void set_value() && noexcept { *terminal += 100; }
  void set_stopped() && noexcept { *terminal += 10; }
  void set_error(auto &&) && noexcept { *terminal += 1; }
};
struct typed_child {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<>;
  template <class>
  using terminal_signatures_for =
      ex::completion_signatures<ex::set_error_t(long)>;
  template <class R> auto subscribe(R r) && {
    return ex::connect(ex::just_error(29L), std::move(r));
  }
};
struct custom_error : delayed {
  template <class T> void set_error(T e) && noexcept {
    if constexpr (std::same_as<T, ex::consumption_error<long>>)
      if (e.index == 0 && e.cause == 29)
        ++*terminal;
  }
};
struct direct_error : delayed {
  template <class T> void set_error(T e) && noexcept {
    if constexpr (std::same_as<T, ex::consumption_error<long>>)
      if (!e.index && e.cause == 29)
        ++*terminal;
  }
};
struct typed {
  using receiver_concept = ex::receiver_tag;
  int &result;
  auto set_next(auto) { return ex::just_error(47); }
  void set_value() && noexcept { result = -1; }
  void set_stopped() && noexcept { result = -2; }
  template <class T> void set_error(T e) && noexcept {
    using expected = ex::consumption_error<ex::consumption_error<int>>;
    if constexpr (std::same_as<T, expected>) {
      if (e.index == 0 && e.cause.index == 0)
        result = e.cause.cause;
    }
  }
};
} // namespace
int main() {
  "a push producer drains four ACKs under two credits"_test = [] {
    for (int mode = 0; mode < 3; ++mode) {
      completion_gate gate;
      std::atomic<int> terminal{}, retired{};
      std::stop_source stop;
      auto seq = ex::merge_each(multi{{&gate, &retired}}, 2);
      auto op = ex::subscribe(std::move(seq),
                              multi_sink{stop.get_token(), &terminal});
      expect(!gate.pending() && !terminal);
      ex::start(op);
      expect(gate.pending() == 2 && !terminal);
      if (mode == 2)
        stop.request_stop();
      expect(gate.complete_one(mode == 1));
      expect(gate.pending() == (mode == 0 ? 2u : 1u) && !terminal);
      while (gate.complete_one()) {
      }
      expect(terminal == (mode == 0 ? 100 : mode == 1 ? 1 : 10));
      expect(retired == (mode == 0 ? 4 : 2));
    }
  };
  "flat_map admits K asynchronous subscription-only children"_test = [] {
    completion_gate gate;
    std::atomic<int> retired{};
    int terminal{}, calls{};
    auto seq = ex::flat_map(
        ex::iterate(std::vector{1, 2, 3}),
        [&](int) {
          ++calls;
          return gated_child{&gate, &retired};
        },
        2);
    auto op =
        ex::subscribe(std::move(seq), delayed{&gate, &retired, {}, &terminal});
    expect(calls == 0);
    ex::start(op);
    expect(gate.pending() == 2 && !terminal && calls == 2);
    expect(gate.complete_one());
    expect(gate.pending() == 2 && !terminal && calls == 3);
    while (gate.complete_one()) {
    }
    expect(retired == 3 && terminal == 1);
  };
  "pull outer admits K subscribe-only children and drains cancellation"_test =
      [] {
        for (bool error : {false, true}) {
          completion_gate gate;
          std::atomic<int> retired{};
          int terminal{};
          auto seq =
              ex::merge(std::vector<gated_child>(3, {&gate, &retired}), 2);
          auto op = ex::subscribe(std::move(seq),
                                  delayed{&gate, &retired, {}, &terminal});
          ex::start(op);
          expect(gate.pending() == 2 && !terminal);
          expect(gate.complete_one(error));
          expect(gate.pending() == (error ? 1u : 2u) && !terminal);
          while (gate.complete_one()) {
          }
          expect(retired == (error ? 2 : 3) && terminal == (error ? 4 : 1));
        }
      };
  "concurrent children share one downstream credit"_test = [] {
    completion_gate gate;
    std::atomic<int> retired{};
    int terminal{};
    auto child = ex::sequence_one(ex::just(7));
    auto op = ex::subscribe(ex::merge(std::vector{child, child, child}, 3),
                            delayed{&gate, &retired, {}, &terminal});
    ex::start(op);
    for (int i = 0; i != 3; ++i) {
      expect(gate.pending() == 1 && !terminal);
      expect(gate.complete_one());
    }
    expect(retired == 3 && terminal == 1);
  };
  "a custom terminal keeps its error type"_test = [] {
    int result{};
    auto seq = ex::merge_each(ex::sequence_one(ex::just(typed_child{})));
    auto op = ex::connect(ex::ignore_all_values(std::move(seq)),
                          custom_error{{nullptr, nullptr, {}, &result}});
    ex::start(op);
    expect(result == 1);
  };
  "custom errors cross adapt_each and the outer boundary"_test = [] {
    int result{};
    auto seq = ex::merge_each(ex::sequence_one(ex::just(
        ex::adapt_each(typed_child{}, [](auto item) { return item; }))));
    auto inner = ex::connect(ex::ignore_all_values(std::move(seq)),
                             custom_error{{nullptr, nullptr, {}, &result}});
    ex::start(inner);
    expect(result == 1);
    auto outer =
        ex::connect(ex::ignore_all_values(ex::merge_each(typed_child{})),
                    direct_error{{nullptr, nullptr, {}, &result}});
    ex::start(outer);
    expect(result == 2);
  };
  "selection keeps both failure indices"_test = [] {
    auto seq = [] {
      return ex::merge_each(
          ex::sequence_one(ex::just(ex::sequence_one(ex::just_error(29)))));
    };
    auto check = [](auto selected) {
      int result{};
      auto op = ex::connect(ex::ignore_all_values(std::move(selected)),
                            typed{result});
      ex::start(op);
      expect(result == 29);
    };
    check(ex::filter_each(seq(), [](int) { return true; }));
    check(ex::take_until(seq(), [](int) { return false; }));
  };
  "second offer waits for ACK"_test = [] { run(false, false); };
  "cancellation drains outstanding ACK"_test = [] { run(true, false); };
  "error after stop wins"_test = [] { run(true, true); };
  "nested typed ACK error retains both indices"_test = [] {
    int result{};
    auto seq = ex::merge_each(
        ex::sequence_one(ex::just(ex::sequence_one(ex::just(1)))));
    auto op = ex::subscribe(std::move(seq), typed{result});
    ex::start(op);
    expect(result == 47);
  };
}
