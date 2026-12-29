#include <flow/execution/extensions.hpp>
#include <flow/execution/hosted.hpp>
#include <flow/memory/resource.hpp>

#include <cstddef>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace ex = flow::execution;

struct session {
  ex::hosted_run_loop compute, output;
  ex::async_semaphore gate{1};
  flow::memory::system_resource memory;
  std::stop_source stop;
  ex::inplace_stop_token child;
  std::thread::id worker;
  std::thread::id caller = std::this_thread::get_id();
  int pulls{}, sum{};
  bool valid = true, success{}, stopped{};
};

struct subscriber {
  using receiver_concept = ex::receiver_tag;
  session &s;
  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_stop_token, s.stop.get_token()},
                   ex::prop{ex::get_allocator,
                            flow::memory::allocator<std::byte>{s.memory}}};
  }

  auto set_next(auto item) {
    auto delayed = ex::let_value(
        ex::async_acquire(s.gate),
        [item = std::move(item)](ex::async_semaphore::permit &) mutable {
          return std::move(item);
        });
    auto work =
        ex::continues_on(std::move(delayed), s.compute.get_scheduler()) |
        ex::let_value([this](int &value) {
          return ex::read_env([this, value](const auto &env) noexcept {
            s.valid &= std::this_thread::get_id() == s.worker &&
                       &ex::get_allocator(env).resource() == &s.memory &&
                       ex::get_stop_token(env) == s.child;

            return value * 2;
          });
        });

    return ex::continues_on(std::move(work), s.output.get_scheduler()) |
           ex::then([this](int value) noexcept {
             s.valid &= std::this_thread::get_id() == s.caller;
             s.sum += value;
           });
  }
  void set_value() && noexcept {
    s.success = true;
    s.output.finish();
  }
  void set_stopped() && noexcept {
    s.stopped = true;
    s.output.finish();
  }
  void set_error(auto &&) && noexcept {
    s.valid = false;
    s.output.finish();
  }
};

bool run(bool cancel) {
  session s;

  auto closed = s.gate.try_acquire();

  auto source = ex::from_next<int>([&] {
    return ex::read_env([&](const auto &env) noexcept {
      s.child = ex::get_stop_token(env);
      ++s.pulls;

      return s.pulls <= 3 ? std::optional{s.pulls} : std::nullopt;
    });
  });
  auto op = ex::subscribe(std::move(source), subscriber{s});
  std::jthread worker([&] { s.compute.run(); });
  s.worker = worker.get_id();

  ex::start(op);
  // No second pull can pass the outstanding acknowledgement.
  const bool paused = s.pulls == 1 && s.sum == 0;

  if (cancel)
    s.stop.request_stop();

  closed.reset();

  s.output.run();
  s.compute.finish();

  worker.join();

  return paused && s.valid && s.stopped == cancel && s.success != cancel &&
         s.pulls == (cancel ? 1 : 4) && s.sum == (cancel ? 0 : 12);
}
} // namespace

int main() {
  auto nested = ex::iterate(std::vector{1, 2, 3}) | ex::flat_map([](int v) {
                  return ex::sequence_one(ex::just(v * 10));
                });

  int sum{};
  auto result = ex::sync_wait(ex::bounded_consume(
      std::move(nested),
      [&](int &value, std::size_t) {
        sum += value;
        return ex::just();
      },
      1));

  return result && sum == 60 && run(false) && run(true) ? 0 : 1;
}
