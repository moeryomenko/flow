#include <boost/ut.hpp>

#include "placement.hpp"

int main() {
  using namespace boost::ut;

  "placement snapshots require matching affinity and identity"_test = [] {
    const perf_placement::snapshot before{true, 3, 10, {{10, {3}}, {11, {3}}}};

    auto after = before;
    expect(perf_placement::matched(before, after, 3));

    after.threads[1].cpus.push_back(4);

    expect(!perf_placement::matched(before, after, 3));

    after = before;

    after.threads.pop_back();

    expect(!perf_placement::matched(before, after, 3));

    after = before;
    after.caller_cpu = 4;

    expect(!perf_placement::matched(before, after, 3));

    after = before;
    after.available = false;

    expect(!perf_placement::matched(before, after, 3));

    after = before;
    after.caller_tid = 99;

    expect(!perf_placement::matched(before, after, 3));
  };

  return cfg<override>.run();
}
