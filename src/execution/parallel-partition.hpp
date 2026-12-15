#pragma once

#include <algorithm>
#include <cstddef>

namespace sched_flow::v2::execution::detail {

enum class partition_kind { fixed, guided };

struct bulk_tuning {
  std::size_t small_limit = 8;
  std::size_t chunks_per_agent = 4;
  partition_kind partition = partition_kind::fixed;
};

constexpr auto ceil_div(std::size_t size, std::size_t divisor) noexcept
    -> std::size_t {
  return size / divisor + (size % divisor != 0);
}

struct bulk_plan {
  std::size_t size;
  std::size_t participants;
  std::size_t grain;
  partition_kind partition;

  constexpr auto end_from(std::size_t begin) const noexcept -> std::size_t {
    auto const remaining = size - begin;
    auto const step =
        partition == partition_kind::guided
            ? std::max(grain, ceil_div(remaining, 2 * participants))
            : grain;

    return begin + std::min(step, remaining);
  }
};

// Width is the validated worker count capped by the pool's queue capacity.
constexpr auto plan_bulk(std::size_t size, std::size_t width,
                         bulk_tuning tuning) noexcept -> bulk_plan {
  if (size <= tuning.small_limit || width == 1)
    return {size, 1, size, partition_kind::fixed};

  const auto participants = std::min(size, width);

  const auto per_agent =
      std::clamp(tuning.chunks_per_agent, std::size_t{1}, std::size_t{8});
  const auto chunks = std::min(size, per_agent * participants);

  return {size, participants, ceil_div(size, chunks), tuning.partition};
}

} // namespace sched_flow::v2::execution::detail
