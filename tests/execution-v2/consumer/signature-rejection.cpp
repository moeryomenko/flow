#include "signature-fixtures.hpp"

namespace signature_test {
#if defined(DIRECT_DEPENDENT)
constexpr auto rejected = ex::get_completion_signatures<dep>();
#elif defined(DIRECT_MALFORMED)
constexpr auto rejected = ex::get_completion_signatures<bad, E>();
#elif defined(RELAY_DEPENDENT)
constexpr auto rejected = ex::get_completion_signatures<relay<dep>>();
#elif defined(INVALID_ALIAS)
using rejected = ex::completion_signatures_of_t<bad, E>;
#elif defined(LOCAL_INITIALIZER)
template <class Child> consteval auto local_relay() {
  constexpr auto value = ex::get_completion_signatures<Child>();
  return value;
}
constexpr auto rejected = local_relay<dep>();
#else
static_assert(exact_int<relay<dep>, E> && ex::dependent_sender<relay<dep>>);
static_assert(constant_query<leaf<>>);
#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
static_assert(!constant_query<bad>);
#endif
#endif
} // namespace signature_test

int main() {}
