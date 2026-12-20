#include "domain-transform-fixtures.hpp"

#if defined(SCHED_FLOW_TEST_INVALID_DOMAIN_TRANSFORM)

int main() {
  using namespace domain_transform_test;
  ex::transform_sender(good{}, start_env<noexcept_failure>{});
}

#endif
