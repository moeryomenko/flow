#include <sched-flow/execution.hpp>

namespace ex = flow::execution;
#ifdef _MSVC_LANG
static_assert(_MSVC_LANG >= 202100L && _MSVC_LANG <= 202302L);
#else
static_assert(__cplusplus >= 202100L && __cplusplus <= 202302L);
#endif
using sender = decltype(ex::just(42));
const void *other_set_value() noexcept;
int receive(sender source);
int main() {
  return other_set_value() == &ex::set_value && receive(ex::just(42)) == 42 ? 0
                                                                            : 1;
}
