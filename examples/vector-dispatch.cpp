#include <flow/execution/hosted.hpp>

#include <utility>

// Registration and buffer ownership belong to the caller.
[[maybe_unused]] static auto
vector_work(flow::cpu::kernel_handle kernel,
            flow::cpu::kernel_bindings bindings,
            flow::execution::task_pool_scheduler task,
            flow::execution::vector_scheduler ves) {
  namespace ex = flow::execution;

  return ex::just(std::move(bindings)) | ex::dispatch_on_vector(kernel) |
         ex::then([] { return 42; }) |
         ex::write_env(ex::env{ex::prop{ex::get_scheduler, task},
                               ex::prop{ex::get_vector_scheduler, ves}});
}
