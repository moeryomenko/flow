#pragma once

#include <sched-flow/runtime.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <utility>

namespace sched_flow::runtime_detail {

struct scheduled_io_queue {
  using time_point = io::scheduler::clock::time_point;
  static constexpr std::size_t capacity = 8;

  std::array<io_work, capacity> entries{};

  // The caller holds the queue lock and delivers the removed work after
  // unlocking. Scan the rest of the queue for the nearest future deadline.
  io_work take(time_point now, bool cancel,
               std::optional<time_point> &next) noexcept {
    auto selected = capacity;
    for (std::size_t offset = 0; offset != capacity; ++offset) {
      const auto index = (cursor_ + offset) % capacity;
      const auto &entry = entries[index];

      if (!entry.complete)
        continue;

      if (!cancel && entry.deadline > now) {
        if (!next || entry.deadline < *next)
          next = entry.deadline;
      } else if (selected == capacity) {
        selected = index;
      }
    }
    if (selected == capacity)
      return {};

    cursor_ = (selected + 1) % capacity;

    return std::exchange(entries[selected], {});
  }

private:
  std::size_t cursor_{};
};

} // namespace sched_flow::runtime_detail
