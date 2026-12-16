#include <sched-flow/detail/native-wait.hpp>

#include <tuple>
#include <utility>

namespace ex = sched_flow::native_detail;

int main() {
  auto adjust = ex::then([](int n) { return n + 1; }) |
                ex::then([](int n) { return n * 2; });
  auto work = ex::just(19) | adjust | ex::let_value([](int &n) {
                return ex::just(n) | ex::then([](int x) { return x + 2; });
              });
  auto result = sched_flow::wait_detail::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
