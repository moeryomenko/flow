#include <flow/execution/extensions.hpp>
#include <flow/execution/hosted.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <exception>
#include <iostream>
#include <latch>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace {
namespace ex = flow::execution;
constexpr std::size_t window = 4;
constexpr std::size_t total = 24;

struct item {
  std::atomic<int> *live;
  std::size_t id;
  item(std::atomic<int> &count, std::size_t index) noexcept
      : live(&count), id(index) {
    ++count;
  }
  item(item &&other) noexcept
      : live(std::exchange(other.live, nullptr)), id(other.id) {}
  ~item() {
    if (live)
      --*live;
  }
};

struct result {
  std::latch done{1};
  int terminals{};
  bool stopped{};
  ex::consumption_report report{};
};

struct receiver {
  using receiver_concept = ex::receiver_tag;
  result &out;
  std::stop_token token;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void finish() noexcept {
    ++out.terminals;
    out.done.count_down();
  }
  void set_value(ex::consumption_report report) && noexcept {
    out.report = report;
    finish();
  }
  void set_stopped() && noexcept {
    out.stopped = true;
    finish();
  }
  void set_error(auto &&) && noexcept { finish(); }
};

bool pipeline(bool cancel) {
  ex::hosted_run_loop cpu, output;

  auto drive = [](ex::hosted_run_loop &loop) {
    return std::jthread([&loop](std::stop_token token) {
      std::stop_callback finish(token, [&loop] { loop.finish(); });

      loop.run();
    });
  };
  auto worker = drive(cpu);
  auto writer = drive(output);

  const auto compute_id = worker.get_id();

  const auto sink_id = writer.get_id();

  // A test gate with no payload. Returning the single permit opens it.
  ex::async_semaphore gate(1);
  auto closed = gate.try_acquire();

  std::atomic<int> live{};

  std::atomic<bool> valid{true};

  std::array<unsigned, total> computed{}, delivered{};

  std::size_t pulls{};

  std::stop_source stop;

  result out;

  auto next = [&] {
    std::optional<item> value;
    if (pulls < total)
      value.emplace(live, pulls);

    ++pulls;

    return ex::just(std::move(value));
  };

  auto process = [&](item &input, std::size_t index) {
    // Deliberately ignore cancellation while gated to demonstrate drain.
    auto ready = ex::unstoppable(ex::async_acquire(gate)) |
                 ex::then([](ex::async_semaphore::permit) noexcept {});
    auto compute = ex::continues_on(std::move(ready), cpu.get_scheduler()) |
                   ex::then([&, index]() noexcept {
                     if (std::this_thread::get_id() != compute_id ||
                         index >= total || input.id != index)
                       valid = false;
                     else
                       ++computed[index];
                   });

    return ex::continues_on(std::move(compute), output.get_scheduler()) |
           ex::then([&, index]() noexcept {
             if (std::this_thread::get_id() != sink_id || index >= total ||
                 input.id != index || computed[index] != 1)
               valid = false;
             else
               ++delivered[index];
           });
  };
  auto op = ex::connect(ex::bounded_consume<item>(next, process, window),
                        receiver{out, stop.get_token()});
  ex::start(op);

  if (cancel)
    stop.request_stop();

  const bool paused =
      pulls == window && live == int(window) && !out.done.try_wait();
  std::cout << "paused pulls=" << pulls << " live=" << live << '\n';

  closed.reset();

  out.done.wait();

  worker.request_stop();

  writer.request_stop();

  worker.join();

  writer.join();

  gate.close();

  std::cout << (out.stopped ? "stopped" : "finished")
            << " completed=" << out.report.completed << " live=" << live
            << '\n';
  if (!paused || !valid || compute_id == sink_id || live != 0 ||
      out.terminals != 1 || out.stopped != cancel)
    return false;
  if (cancel)
    return pulls == window;

  for (std::size_t i = 0; i < total; ++i)
    if (computed[i] != 1 || delivered[i] != 1)
      return false;

  return pulls == total + 1 && out.report.completed == total &&
         out.report.peak_occupied == window;
}
} // namespace

int main() try {
  return pipeline(false) && pipeline(true) ? 0 : 1;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
