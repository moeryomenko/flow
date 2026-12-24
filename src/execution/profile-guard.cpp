#include <flow/detail/execution/protocol.hpp>

#include "execution-registry-export.hpp"

#include <cstdio>
#include <cstdlib>

#if defined(FLOW_EXECUTION_STRICT_CXX26)
#define FLOW_EXECUTION_PROFILE_ID 3
#elif defined(FLOW_EXECUTION_CXX26_PACKS)
#define FLOW_EXECUTION_PROFILE_ID 2
#else
#define FLOW_EXECUTION_PROFILE_ID 1
#endif

extern "C" FLOW_EXECUTION_PROFILE_REGISTRY_EXPORT int
flow_execution_register_profile(int) noexcept;

extern "C" {
int flow_execution_profile_anchor = FLOW_EXECUTION_PROFILE_ID;
}

namespace flow::execution::detail {
#if defined(FLOW_EXECUTION_STRICT_CXX26)
int require_strict_execution_profile() noexcept {
#elif defined(FLOW_EXECUTION_CXX26_PACKS)
int require_compat_execution_profile() noexcept {
#else
int require_portable_execution_profile() noexcept {
#endif
  if (flow_execution_profile_anchor != FLOW_EXECUTION_PROFILE_ID ||
      flow_execution_register_profile(FLOW_EXECUTION_PROFILE_ID) != 0) {
    std::fputs("Flow execution profiles are incompatible\n", stderr);
    std::abort();
  }
  return 0;
}
} // namespace flow::execution::detail

#undef FLOW_EXECUTION_PROFILE_ID
