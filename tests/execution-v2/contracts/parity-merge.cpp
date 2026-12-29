#include "bounded-support.hpp"
#include <array>
#include <boost/ut.hpp>

using namespace boost::ut;
using namespace test_support;
struct summary {
  int terminals{};
  int code{};
  std::size_t done{};
  bool nested{};
};
struct result_receiver {
  using receiver_concept = ex::receiver_tag;
  summary *out;
  std::stop_token token;
  auto get_env() const noexcept { return root_environment(token); }
  void set_value(ex::consumption_report r) && noexcept {
    ++out->terminals;
    out->code = 1;
    out->done = r.completed;
  }
  void set_stopped() && noexcept {
    ++out->terminals;
    out->code = -1;
  }
  template <class E> void set_error(E &&e) && noexcept {
    ++out->terminals;
    out->code = -2;
    if constexpr (requires { e.cause.index; })
      out->nested = e.index == 0u && e.cause.index == 0u;
  }
};

auto children() {
  using Child = decltype(ex::iterate(std::vector<int>{}));
  std::vector<Child> inputs;
  for (int i = 0; i != 3; ++i)
    inputs.push_back(ex::iterate(std::vector{10 * i, 10 * i + 1}));
  return inputs;
}

int main() {
  "at most two inner subscriptions and one process per active child"_test = [] {
    summary out;
    std::array<completion_gate, 3> gates;
    std::array<int, 3> calls{};
    int sum = 0;
    auto s = ex::bounded_merge(
        children(),
        [&](int &item, std::size_t i, std::size_t j) {
          if (std::size_t(calls[i]++) != j)
            std::terminate();
          sum += item;
          return gated_process{&gates[i], nullptr, true};
        },
        2);
    auto op = ex::connect(std::move(s), result_receiver{&out, {}});
    expect(sum == 0);
    ex::start(op);
    expect(calls == std::array{1, 1, 0});
    expect(gates[1].complete_one() && gates[1].complete_one());
    expect(calls == std::array{1, 2, 1} && !out.terminals);
    expect(gates[2].complete_one() && gates[2].complete_one());
    expect(gates[0].complete_one() && gates[0].complete_one());
    expect(sum == 63 && out.terminals == 1 && out.code == 1 && out.done == 3u);
  };
  "first nested failure cancels siblings and waits for retirement"_test = [] {
    for (bool error : {false, true}) {
      std::stop_source stop;
      summary out;
      std::array<completion_gate, 3> gates;
      int calls = 0;
      auto s = ex::bounded_merge_each(
          ex::iterate(children()),
          [&](int &, std::size_t i, std::size_t) {
            ++calls;
            return gated_process{&gates[i], nullptr, true};
          },
          2);
      auto op =
          ex::connect(std::move(s), result_receiver{&out, stop.get_token()});
      ex::start(op);
      expect(calls == 2);
      if (!error)
        stop.request_stop();
      expect(gates[0].complete_one(error));
      expect(!out.terminals && calls == 2);
      expect(gates[1].complete_one());
      expect(out.terminals == 1 && out.code == (error ? -2 : -1));
      expect(!error || out.nested);
    }
  };
}
