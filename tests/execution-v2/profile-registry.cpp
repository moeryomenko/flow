#include "execution-registry-export.hpp"

#include <boost/ut.hpp>

#include <atomic>
#include <barrier>
#include <thread>
#include <vector>

extern "C" SCHED_FLOW_EXECUTION_PROFILE_REGISTRY_EXPORT int
sched_flow_execution_register_profile(int) noexcept;

int main() {
  using namespace boost::ut;

  "concurrent profile selection remains consistent"_test = [] {
    for (const int profile : {0, -1, 4})
      expect(sched_flow_execution_register_profile(profile) == 1);

    constexpr int workers = 12;
    std::barrier gate(workers);

    std::atomic<unsigned> winners{0};

    std::atomic<bool> inconsistent{false};

    std::vector<std::jthread> threads;

    threads.reserve(workers);

    for (int i = 0; i < workers; ++i) {
      threads.emplace_back([&, profile = 1 + i % 3] {
        gate.arrive_and_wait();

        const int first = sched_flow_execution_register_profile(profile);
        if (first != 0 && first != 1)
          inconsistent.store(true, std::memory_order_relaxed);
        if (first == 0)
          winners.fetch_or(1u << static_cast<unsigned>(profile),
                           std::memory_order_relaxed);
        for (int n = 0; n < 1000; ++n)
          if (sched_flow_execution_register_profile(profile) != first)
            inconsistent.store(true, std::memory_order_relaxed);
      });
    }

    threads.clear(); // joins all workers before inspecting the result
    const unsigned result = winners.load(std::memory_order_relaxed);
    expect(!inconsistent.load(std::memory_order_relaxed));
    expect(result == 2u || result == 4u || result == 8u);

    for (const int profile : {0, -1, 4})
      expect(sched_flow_execution_register_profile(profile) == 1);

    for (int profile = 1; profile <= 3; ++profile)
      expect((sched_flow_execution_register_profile(profile) == 0) ==
             (result == (1u << static_cast<unsigned>(profile))));
  };
}
