#include <flow/ext/queue.hpp>

#include <array>
#include <barrier>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <thread>
#include <utility>

#if defined(FLOW_QUEUE_REQUIRE_TSAN)
#if defined(__clang__)
#if !__has_feature(thread_sanitizer)
#error "Expected Clang ThreadSanitizer instrumentation"
#endif
#elif !defined(__SANITIZE_THREAD__)
#error "Expected GCC ThreadSanitizer instrumentation"
#endif
#endif

void run_static_queue_checks();

namespace {
namespace ex = flow::native_detail;
using queue_type = flow::bounded_queue<int>;
static_assert(!ex::detail::execution_exceptions);

void check(bool ok) {
  if (!ok)
    std::abort();
}

enum class result : std::uint8_t { pending, value, stopped, closed };
struct observation {
  result channel = result::pending;
  int value = 0;
  unsigned calls = 0;
};

struct environment {
  flow::inplace_stop_token token;
  ex::inline_scheduler query(ex::get_scheduler_t) const noexcept { return {}; }
  auto query(flow::get_stop_token_t) const noexcept { return token; }
};

struct receiver {
  using receiver_concept = ex::receiver_t;
  observation *out;
  environment env;
  std::optional<ex::static_operation> *self;

  environment get_env() const noexcept { return env; }

  void finish(result channel, int value = 0) noexcept {
    ++out->calls;
    out->channel = channel;
    out->value = value;

    if (self)
      self->reset();
  }
  void set_value(int value) && noexcept { finish(result::value, value); }
  void set_value() && noexcept { finish(result::value); }
  void set_error(flow::queue_status s) && noexcept {
    check(s == flow::queue_status::closed);

    finish(result::closed);
  }
  void set_error(flow::queue_resource_error) && noexcept { std::abort(); }
  void set_error(flow::queue_delivery_error) && noexcept { std::abort(); }
  void set_stopped() && noexcept { finish(result::stopped); }
};

template <class Sender, class Action>
void parked(Sender sender, observation &out, flow::inplace_stop_source &stop,
            Action action) {
  constexpr auto layout =
      *ex::static_connection_requirements<Sender, receiver>();

  alignas(layout.alignment) std::array<std::byte, layout.bytes> backing;

  ex::static_operation_storage storage(backing);
  std::optional<ex::static_operation> op;
  auto prepared = ex::try_prepare_static_connection(
      storage, std::move(sender), receiver{&out, {stop.get_token()}, &op});
  check(prepared.has_value());
  op.emplace(std::move(*prepared));
  ex::start(*op);

  check(out.calls == 0 && !storage.idle());
  // Each action joins all participating threads, including a racing callback.
  action();
  check(!op && storage.idle() && out.calls == 1);
}

void handoff_and_refill() {
  std::array<std::optional<int>, 1> slots{};
  auto q = queue_type::try_from_storage(slots, {1, 4096});
  check(q.has_value());

  flow::inplace_stop_source stop;

  observation read, write;
  parked(q->async_pop(), read, stop,
         [&] { std::jthread peer([&] { check(q->push(7)); }); });

  check(read.channel == result::value && read.value == 7);

  check(q->push(8));
  parked(q->async_push(9), write, stop,
         [&] { std::jthread peer([&] { check(q->pop() == 8); }); });

  check(write.channel == result::value);

  q->close();
  check(q->pop() == 9 && !q->pop());
}

enum class event : std::uint8_t { push, close, stop };
void race(event left, event right) {
  std::array<std::optional<int>, 3> slots{};
  auto q = queue_type::try_from_storage(slots, {1, 4096});
  check(q.has_value());

  flow::inplace_stop_source stop;

  observation read;

  bool pushed = false;
  parked(q->async_pop(), read, stop, [&] {
    std::barrier start(2);
    auto run = [&](event e) {
      start.arrive_and_wait();

      switch (e) {
      case event::push:
        pushed = q->push(42);

        break;
      case event::close:
        q->close();

        break;
      case event::stop:
        check(stop.request_stop());

        break;
      }
    };
    std::jthread a(run, left), b(run, right);
  });
  q->close();

  const bool has_push = left == event::push;
  if (read.channel == result::value) {
    check(has_push && pushed && read.value == 42);
  } else if (read.channel == result::stopped) {
    check(right == event::stop);

    if (has_push)
      check(pushed && q->pop() == 42);
  } else {
    check(read.channel == result::closed && !pushed &&
          (left == event::close || right == event::close));
  }

  check(!q->pop());
}

void blocking_ring() {
  std::array<std::optional<int>, 3> slots{};
  auto q = queue_type::try_from_storage(slots);
  check(q.has_value());

  constexpr int count = 2048;

  std::jthread reader([&] {
    for (int i = 0; i != count; ++i)
      check(q->pop() == i);

    check(!q->pop());
  });
  for (int i = 0; i != count; ++i)
    check(q->push(i));

  q->close();

  reader.join();
}
} // namespace

int main() {
  run_static_queue_checks();

  handoff_and_refill();

  blocking_ring();

  for (int i = 0; i != 32; ++i) {
    race(event::push, event::stop);

    race(event::push, event::close);

    race(event::close, event::stop);
  }
}
