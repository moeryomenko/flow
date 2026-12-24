#include <array>
#include <boost/ut.hpp>
#include <flow/memory/cache_budget.hpp>
#include <span>
#include <stdexcept>

using namespace sched_flow::memory;

int main() {
  using namespace boost::ut;

  "cache budget accepts normal, zero and empty domains"_test = [] {
    const std::array slots{cache_budget_slot{8, 4, 10},
                           cache_budget_slot{8, 4, 10}};
    expect(nothrow([&] { const cache_budget_domain normal(10, slots); }));
    expect(nothrow([&] { const cache_budget_domain zero(0, slots); }));
    expect(nothrow([] { const cache_budget_domain empty(0, {}); }));
  };

  "cache budget rejects zero-sized slot fields"_test = [] {
    for (auto slot : {cache_budget_slot{0, 3, 2}, cache_budget_slot{3, 0, 2}}) {
      expect(throws<std::invalid_argument>(
          [&] { const cache_budget_domain invalid(10, std::span{&slot, 1}); }));
    }
  };

  return cfg<override>.run();
}
