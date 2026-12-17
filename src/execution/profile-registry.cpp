#include "execution-registry-export.hpp"

#include <atomic>

namespace {
// Monotonic selection: 0 (unselected) -> one supported profile.
// This object never publishes any other data.
constinit std::atomic<int> selected{0};
} // namespace

extern "C" SCHED_FLOW_EXECUTION_PROFILE_REGISTRY_EXPORT int
sched_flow_execution_register_profile(int profile) noexcept {
  // A nonzero selection is already valid, so invalid IDs cannot match it.
  int expected = selected.load(std::memory_order_relaxed);
  if (expected != 0) [[likely]]
    return expected == profile ? 0 : 1;

  if (profile < 1 || profile > 3)
    return 1;
  if (selected.compare_exchange_strong(expected, profile,
                                       std::memory_order_relaxed))
    return 0;

  return expected == profile ? 0 : 1;
}
