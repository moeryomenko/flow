#include <boost/ut.hpp>
#include <flow/execution.hpp>

#include <atomic>
#include <exception>
#include <execution>
#include <latch>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ex = flow::execution;
using namespace boost::ut;

namespace {
struct stop_receiver {
  using receiver_concept = ex::receiver_tag;
  ex::inplace_stop_token token;
  std::latch &done;
  bool &stopped;

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_value() && noexcept { done.count_down(); }
  void set_error(const std::exception_ptr &) && noexcept { done.count_down(); }
  void set_stopped() && noexcept {
    stopped = true;
    done.count_down();
  }
};

template <class Scheduler> void exercise(Scheduler q) {
  std::atomic<int> count{0};
  auto work =
      ex::bulk(ex::schedule(q), ex::par, 8, [&](int) noexcept { ++count; });
  auto observed = ex::let_value(
      std::move(work), [] { return ex::read_env(ex::get_start_scheduler); });
  expect(count.load() == 0);
  auto result = ex::sync_wait(std::move(observed));
  expect(result && std::get<0>(*result) == q);
  expect(count.load() == 8);

  auto chunked = [&] {
    return ex::bulk_chunked(ex::schedule(q), ex::par, 8,
                            [&](int, int) noexcept { ++count; });
  };
  ex::inplace_stop_source source;
  std::latch done{1};
  bool stopped = false;
  auto op =
      ex::connect(chunked(), stop_receiver{source.get_token(), done, stopped});
  static_assert(!std::is_move_constructible_v<decltype(op)>);
  expect(!done.try_wait());
  expect(count.load() == 8);
  source.request_stop();
  ex::start(op);
  done.wait();
  expect(stopped);
  expect(count.load() == 8);

  auto r = ex::sync_wait(ex::write_env(
      chunked(), ex::prop{ex::get_stop_token, source.get_token()}));
  expect(!r);
  expect(count.load() == 8);
}
} // namespace

int main() {
  "parallel bulk reads the environment through complete storage"_test = [] {
    exercise(ex::get_parallel_scheduler());
  };
  "task bulk reads the environment through complete storage"_test = [] {
    exercise(ex::task_scheduler{ex::inline_scheduler{}});
  };
}
