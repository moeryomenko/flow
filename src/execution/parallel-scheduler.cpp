#include "../cpu/workers/hosted-parallel.hpp"
#include "parallel-pool.hpp"

namespace sched_flow::v2::execution::parallel_scheduler_replacement {

auto query_parallel_scheduler_backend()
    -> std::shared_ptr<parallel_scheduler_backend> {
  using Backend = std::shared_ptr<parallel_scheduler_backend>;

  using Access = ::sched_flow::execution::hosted_parallel_access;

  alignas(Backend) static std::byte storage[sizeof(Backend)];
  // Keep the worker pool available through late static completion.
  static const auto *backend = std::construct_at(
      reinterpret_cast<Backend *>(storage),
      std::make_shared<detail::parallel_pool>(Access::default_width(),
                                              Access::default_capacity()));

  return *backend;
}

} // namespace sched_flow::v2::execution::parallel_scheduler_replacement
