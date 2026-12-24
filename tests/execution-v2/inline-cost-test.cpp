#include "inline-cost.hpp"

#include <boost/ut.hpp>

int main() {
  using namespace boost::ut;

  "inline path completes without allocation"_test = [] {
    const auto result = measure_inline_cost();

    expect(result.output == 42);
    expect(result.allocations == 0);
  };

  return cfg<override>.run();
}
