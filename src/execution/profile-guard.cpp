#include <sched-flow/detail/execution/protocol.hpp>

#include "execution-registry-export.hpp"

#include <cstdio>
#include <cstdlib>

#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
#define SCHED_FLOW_EXECUTION_PROFILE_ID 3
#elif defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
#define SCHED_FLOW_EXECUTION_PROFILE_ID 2
#else
#define SCHED_FLOW_EXECUTION_PROFILE_ID 1
#endif

extern "C" SCHED_FLOW_EXECUTION_PROFILE_REGISTRY_EXPORT int
sched_flow_execution_register_profile(int) noexcept;

extern "C" {
int sched_flow_execution_profile_anchor = SCHED_FLOW_EXECUTION_PROFILE_ID;
}

namespace flow::execution::detail {
#if defined(SCHED_FLOW_EXECUTION_STRICT_CXX26)
int require_strict_execution_profile() noexcept {
#elif defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
int require_compat_execution_profile() noexcept {
#else
int require_portable_execution_profile() noexcept {
#endif
  if (sched_flow_execution_profile_anchor != SCHED_FLOW_EXECUTION_PROFILE_ID ||
      sched_flow_execution_register_profile(SCHED_FLOW_EXECUTION_PROFILE_ID) !=
          0) {
    std::fputs("Sched-Flow execution profiles are incompatible\n", stderr);
    std::abort();
  }
  return 0;
}
} // namespace flow::execution::detail

#undef SCHED_FLOW_EXECUTION_PROFILE_ID
