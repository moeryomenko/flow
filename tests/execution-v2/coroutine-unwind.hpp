#pragma once

#include <sched-flow/execution.hpp>

#include <cstddef>
#include <memory>
#include <stdexcept>

namespace coroutine_unwind_test {
struct counts {
  unsigned allocated = 0;
  unsigned deallocated = 0;
};

template <class T> struct allocator {
  using value_type = T;
  counts *record;
  explicit allocator(counts &value) noexcept : record(&value) {}
  template <class U>
  allocator(const allocator<U> &other) noexcept : record(other.record) {}
  T *allocate(std::size_t n) {
    auto *memory = std::allocator<T>{}.allocate(n);
    ++record->allocated;

    return memory;
  }
  void deallocate(T *memory, std::size_t n) noexcept {
    ++record->deallocated;
    std::allocator<T>{}.deallocate(memory, n);
  }
};

struct throwing_move {
  throwing_move() = default;
  throwing_move(const throwing_move &) noexcept = default;
  throwing_move(throwing_move &&);
};

flow::execution::task<int> make_task(std::allocator_arg_t, allocator<std::byte>,
                                     throwing_move);
} // namespace coroutine_unwind_test
