#include <sched-flow/hosted.hpp>
#include <sched-flow/sync_wait.hpp>

#include <functional>
#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

namespace ex = sched_flow::execution;

int main() {
  // The threads drive the loops. when_all only joins the results.
  ex::run_loop left, right;

  auto drive = [](std::stop_token stop, ex::run_loop &loop) {
    std::stop_callback finish(stop, [&] { loop.finish(); });

    loop.run();
  };
  std::jthread a(drive, std::ref(left));
  std::jthread b(drive, std::ref(right));
  auto work = ex::when_all(ex::starts_on(left.get_scheduler(), ex::just(20)),
                           ex::starts_on(right.get_scheduler(), ex::just(22))) |
              ex::continues_on(left.get_scheduler()) |
              ex::then([](int x, int y) { return x + y; });
  auto result = sched_flow::this_thread::sync_wait(std::move(work));

  return result && std::get<0>(*result) == 42 ? 0 : 1;
}
