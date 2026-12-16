#include <sched-flow/execution/hosted.hpp>

#include <sched-flow/hosted.hpp>
#include <sched-flow/memory.hpp>

#ifdef HAS_NATIVE_RUNTIME
#include <sched-flow/execution/runtime.hpp>
#endif

#ifdef _MSVC_LANG
static_assert(_MSVC_LANG >= 202400L);
#else
static_assert(__cplusplus >= 202400L);
#endif

bool configure_legacy(sched_flow::memory::root_account &);
bool check_reversed();
const flow::execution::schedule_t *reversed_schedule() noexcept;
const flow::execution::sync_wait_t *reversed_wait() noexcept;

#ifdef HAS_NATIVE_RUNTIME
bool requirements_match(const sched_flow::runtime_config &,
                        const sched_flow::initialization_error &);
#endif

int main() {
  sched_flow::memory::root_account root;
  if (!configure_legacy(root) || !root.try_usage() || !check_reversed() ||
      reversed_schedule() != &flow::execution::schedule ||
      reversed_wait() != &flow::execution::sync_wait) {
    return 1;
  }

#ifdef HAS_NATIVE_RUNTIME
  const sched_flow::runtime_config config{};
  const auto layout = sched_flow::runtime_requirements(config);
  if (layout || !requirements_match(config, layout.error())) {
    return 2;
  }
#endif

  return 0;
}
