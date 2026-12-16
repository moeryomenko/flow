#pragma once

#include <sched-flow/hosted.hpp>

#include <atomic>
#include <cstddef>

namespace sched_flow::native_detail {

struct hosted_parallel_work {
  void (*complete)(hosted_parallel_work &, void *agent) noexcept;
};

// For the private portable pool dedicated to v2 parallel scheduling.
struct hosted_parallel_access {
  static auto default_width() noexcept -> std::size_t;
  static auto default_capacity() noexcept -> std::size_t;
  static auto publish(fixed_thread_pool &, hosted_parallel_work &) noexcept
      -> detail::pool_publication;

  // Only from a settled callback on its own still-active worker frame.
  static bool help_or_arm(void *agent, std::atomic<unsigned> &event) noexcept;
  static void disarm(void *agent, std::atomic<unsigned> &event) noexcept;
};

} // namespace sched_flow::native_detail
