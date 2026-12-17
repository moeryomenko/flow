#include "coroutine-unwind.hpp"

flow::execution::task<int>
coroutine_unwind_test::make_task(std::allocator_arg_t, allocator<std::byte>,
                                 throwing_move) {
  co_return 42;
}
