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
}
