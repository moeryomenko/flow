#include "domain-transform-fixtures.hpp"

#if defined(SCHED_FLOW_TEST_INVALID_DOMAIN_TRANSFORM)

namespace {

namespace ex = flow::execution;
using signature_test::good;

struct mismatched {
  signature_test::leaf<> transform_sender(ex::start_t, good,
                                          const auto &) const noexcept;
};

} // namespace

int main() {
  using domain = ex::indeterminate_domain<mismatched>;
  ex::transform_sender(good{}, domain_transform_test::start_env<domain>{});
}

#endif
