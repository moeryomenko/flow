#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace flow::execution {
namespace detail {
template <class Slot, class Alloc> class consumption_slots;
}

struct consumption_layout {
  std::size_t bytes;
  std::size_t alignment;
};

// One exclusive lease. Both the object and its backing must outlive the
// control and any retirement holds. There is no implicit heap fallback.
class consumption_storage {
  template <class, class> friend class detail::consumption_slots;
  std::span<std::byte> bytes_;
  std::atomic_flag leased_{};

public:
  explicit consumption_storage(std::span<std::byte> bytes) noexcept
      : bytes_(bytes) {}
  bool busy() const noexcept { return leased_.test(std::memory_order_acquire); }
};

struct consumption_limits {
  std::size_t max_inflight;
  std::size_t max_bytes = std::numeric_limits<std::size_t>::max();
  std::size_t reserve_per_pull = 0;
  std::size_t max_reorder = 65535;
  consumption_storage *storage = nullptr;
};

namespace detail {
inline void validate_consumption(consumption_limits l) {
  if (!l.max_inflight || l.max_inflight > 65536 || l.max_reorder > 65535 ||
      l.reserve_per_pull > l.max_bytes ||
      (!l.reserve_per_pull &&
       l.max_bytes != std::numeric_limits<std::size_t>::max()))
    throw std::invalid_argument("invalid bounded_consume limits");
}

class consumption_budget {
  consumption_limits limits_;
  std::size_t used_{};

public:
  explicit consumption_budget(consumption_limits l) : limits_(l) {
    validate_consumption(l);
  }
  bool available(std::size_t occupied, bool ordered) const noexcept {
    return occupied < limits_.max_inflight &&
           (!ordered || occupied <= limits_.max_reorder) &&
           limits_.reserve_per_pull <= limits_.max_bytes - used_;
  }
  std::size_t reserve() noexcept {
    used_ += limits_.reserve_per_pull;
    return limits_.reserve_per_pull;
  }
  void shrink(std::size_t &charge, std::size_t actual) {
    if (actual > charge)
      throw std::length_error("item exceeds declared pull reservation");

    used_ -= charge - actual;
    charge = actual;
  }
  void release(std::size_t &charge) noexcept {
    used_ -= charge;
    charge = 0;
  }
  std::size_t used() const noexcept { return used_; }
};

// A ring of pointers embedded in the slots. The driver admits at most
// capacity consecutive uncommitted indices, so generations cannot collide.
template <class Slot> class consumption_order {
  std::size_t expected_{};

public:
  template <class Slots> void insert(Slots &slots, Slot &s) noexcept {
    auto &cell = slots[*s.index % slots.size()].pending;
    if (cell)
      std::terminate();
    cell = &s;
  }
  template <class Slots> Slot *take(Slots &slots) noexcept {
    auto &cell = slots[expected_ % slots.size()].pending;
    if (!cell || *cell->index != expected_)
      return nullptr;

    ++expected_;

    return std::exchange(cell, nullptr);
  }
};

template <class Slot, class Alloc> class consumption_slots {
  std::optional<std::vector<Slot, Alloc>> owned_;
  consumption_storage *storage_;
  std::size_t live_{};
  Slot *address(std::size_t n) const noexcept {
    return reinterpret_cast<Slot *>(storage_->bytes_.data() + sizeof(Slot) * n);
  }
  void reset() noexcept {
    while (live_)
      std::destroy_at(std::launder(address(--live_)));

    storage_->leased_.clear(std::memory_order_release);
  }

public:
  static consumption_layout layout(std::size_t n) {
    if (!n || n > 65536 ||
        n > std::numeric_limits<std::size_t>::max() / sizeof(Slot))
      throw std::length_error("bounded_consume slot count");

    return {n * sizeof(Slot), alignof(Slot)};
  }
  consumption_slots(consumption_limits l, const Alloc &alloc)
      : storage_(l.storage) {
    auto required = layout(l.max_inflight);
    if (!storage_) {
      owned_.emplace(l.max_inflight, alloc);
      return;
    }
    if (storage_->bytes_.size() < required.bytes ||
        reinterpret_cast<std::uintptr_t>(storage_->bytes_.data()) %
            required.alignment)
      throw std::length_error("bounded_consume slot layout");
    if (storage_->leased_.test_and_set(std::memory_order_acquire))
      throw std::logic_error("bounded_consume slot storage busy");
    try {
      while (live_ < l.max_inflight) {
        std::construct_at(address(live_));
        ++live_;
      }
    } catch (...) {
      reset();
      throw;
    }
  }
  consumption_slots(const consumption_slots &) = delete;
  ~consumption_slots() {
    if (storage_)
      reset();
  }
  std::size_t size() const noexcept {
    return storage_ ? live_ : owned_->size();
  }
  Slot &operator[](std::size_t n) noexcept {
    return storage_ ? *std::launder(address(n)) : (*owned_)[n];
  }
};
} // namespace detail
} // namespace flow::execution
