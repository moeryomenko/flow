#include <sched-flow/execution/hosted.hpp>

#include <sched-flow/hosted.hpp>
#include <sched-flow/memory.hpp>

#ifdef HAS_NATIVE_RUNTIME
#include <sched-flow/execution/runtime.hpp>
#endif

#ifdef _MSVC_LANG
#define EXECUTION_CONSUMER_LANGUAGE _MSVC_LANG
#else
#define EXECUTION_CONSUMER_LANGUAGE __cplusplus
#endif
#if defined(EXPECT_EXECUTION_CXX26)
static_assert(EXECUTION_CONSUMER_LANGUAGE >= 202400L);
#else
static_assert(EXECUTION_CONSUMER_LANGUAGE >= 202100L &&
              EXECUTION_CONSUMER_LANGUAGE <= 202302L);
#endif
#undef EXECUTION_CONSUMER_LANGUAGE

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
