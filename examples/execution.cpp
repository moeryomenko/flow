#include <sched-flow/v2/execution.hpp>

#include <tuple>
#include <utility>

int main() {
  namespace ex = sched_flow::v2::execution;

  auto increment = ex::then([](int v) noexcept { return v + 1; });
  auto twice = ex::then([](int v) noexcept { return 2 * v; });
  auto work = ex::just(20) | (increment | twice);
  auto result = sched_flow::v2::this_thread::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
