#include <sched-flow/execution/hosted.hpp>

#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

namespace ex = flow::execution;

int main() {
  ex::hosted_run_loop loop;
  std::jthread driver([&](std::stop_token stop) {
    std::stop_callback finish(stop, [&] { loop.finish(); });
    loop.run();
  });
  auto work = ex::schedule(loop.get_scheduler()) |
              ex::then([]() noexcept { return 42; });
  auto result = ex::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
