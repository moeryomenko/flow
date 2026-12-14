#pragma once

#include <sched-flow/runtime.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

namespace sched_flow::runtime_detail {

struct managed_lifecycle_identity {
  std::uint64_t generation;
  std::uint64_t offer;
  flow::flow_handle flow;
  bool operator==(managed_lifecycle_identity const &) const noexcept = default;
};

enum class managed_lifecycle_event {
  handoff,
  capture_begin,
  capture_end,
  slot_released,
  delivery_enter,
  delivery_return,
  tail_complete,
};

// Set up before the first managed offer. The fixture and its context must
// outlive join. Only the I/O owner calls the probe, outside runtime locks.
struct managed_lifecycle_probe {
  void *context;
  void (*tail)(void *, managed_lifecycle_identity) noexcept;
  void (*trace)(void *, managed_lifecycle_identity, managed_lifecycle_event,
                std::chrono::steady_clock::time_point) noexcept = nullptr;
};

auto observe_managed_lifecycle(runtime &,
                               managed_lifecycle_probe const &) noexcept
    -> std::uint64_t;

// One publication per accepted flow. A fixture keeps this storage alive
// through join, including after the final observer reads the count.
struct managed_tail_counter {
  std::atomic<std::uint64_t> confirmed{};

  void publish() noexcept { confirmed.fetch_add(1, std::memory_order_release); }

  auto count() const noexcept -> std::uint64_t {
    return confirmed.load(std::memory_order_acquire);
  }

  bool
  wait_until(std::uint64_t expected,
             std::chrono::steady_clock::time_point deadline) const noexcept {
    while (count() < expected) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;

      std::this_thread::yield();
    }

    return count() == expected;
  }
};

} // namespace sched_flow::runtime_detail
