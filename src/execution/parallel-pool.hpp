#pragma once

#include "parallel-partition.hpp"

#include <sched-flow/detail/execution/parallel-backend.hpp>
#include <sched-flow/hosted.hpp>

namespace sched_flow::v2::execution::detail {

// The process resource outlives every operation. A scoped fixture must keep
// its owner alive through finish and join from a thread outside the pool.
class parallel_pool final
    : public parallel_scheduler_replacement::parallel_scheduler_backend {
  using receiver_proxy = parallel_scheduler_replacement::receiver_proxy;
  using bulk_proxy = parallel_scheduler_replacement::bulk_item_receiver_proxy;

public:
  parallel_pool(std::size_t width, std::size_t capacity, bulk_tuning = {});

  void schedule(receiver_proxy &, std::span<std::byte>) noexcept override;
  void schedule_bulk_chunked(std::size_t, bulk_proxy &,
                             std::span<std::byte>) noexcept override;
  void schedule_bulk_unchunked(std::size_t, bulk_proxy &,
                               std::span<std::byte>) noexcept override;

  void finish() noexcept { pool_.finish(); }
  void join() noexcept { pool_.join(); }

private:
  void schedule_bulk(std::size_t, bulk_proxy &, std::span<std::byte>,
                     bool chunked) noexcept;

  ::sched_flow::execution::fixed_thread_pool pool_;
  const std::size_t bulk_width_;
  const bulk_tuning tuning_;
};

} // namespace sched_flow::v2::execution::detail
