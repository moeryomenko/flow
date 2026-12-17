#include "coroutine-unwind.hpp"

coroutine_unwind_test::throwing_move::throwing_move(throwing_move &&) {
  throw std::runtime_error("coroutine argument");
}

// This separate translation unit lets the allocation test observe the task
// without assuming that a coroutine frame is always allocated.
void observe_task_storage(const void *) noexcept {}
