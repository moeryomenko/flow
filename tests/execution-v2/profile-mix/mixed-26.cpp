#include <sched-flow/execution.hpp>

#include <tuple>
#include <utility>

namespace ex = flow::execution;
#ifdef _MSVC_LANG
static_assert(_MSVC_LANG > 202302L);
#else
static_assert(__cplusplus > 202302L);
#endif
using sender = decltype(ex::just(42));
const void *other_set_value() noexcept { return &ex::set_value; }
int receive(sender source) {
  auto result = ex::sync_wait(std::move(source));
  return result ? std::get<0>(*result) : -1;
}
