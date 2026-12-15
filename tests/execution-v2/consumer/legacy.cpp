#include <sched-flow/hosted.hpp>
#include <sched-flow/memory.hpp>
#include <sched-flow/sync_wait.hpp>

#ifdef HAS_NATIVE_RUNTIME
#include <sched-flow/runtime.hpp>
#endif

#include <tuple>

#ifdef _MSVC_LANG
static_assert(_MSVC_LANG >= 202100L && _MSVC_LANG < 202400L);
#else
static_assert(__cplusplus >= 202100L && __cplusplus < 202400L);
#endif

bool configure_legacy(sched_flow::memory::root_account &account) {
  namespace ex = sched_flow::execution;

  const auto result = sched_flow::this_thread::sync_wait(
      ex::just(41) | ex::then([](int value) noexcept { return value + 1; }));

  return result && std::get<0>(*result) == 42 &&
         account.configure(64, 64, 1).has_value();
}

#ifdef HAS_NATIVE_RUNTIME
bool requirements_match(const sched_flow::runtime_config &config,
                        const sched_flow::initialization_error &expected) {
  const auto result = sched_flow::runtime_requirements(config);
  return !result && result.error().cause == expected.cause &&
         result.error().field == expected.field;
}
#endif
