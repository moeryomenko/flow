#include "execution-registry-export.hpp"

#include <atomic>

extern "C" SCHED_FLOW_EXECUTION_PROFILE_REGISTRY_EXPORT int
sched_flow_execution_register_profile(int profile) noexcept {
  static std::atomic<int> selected{0};

  int expected = 0;
  if (selected.compare_exchange_strong(expected, profile,
                                       std::memory_order_relaxed))
    return 0;

  return expected == profile ? 0 : 1;
}
