#include "target.hpp"

#include <boost/ut.hpp>
#include <flow/execution.hpp>

#include <cstddef>
#include <functional>
#include <latch>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace {
namespace ex = flow::execution;
using boost::ut::expect;
using contract_test::delivery;
using contract_test::target_scheduler;

struct allocations {
  unsigned allocated = 0;
  unsigned freed = 0;

  void check() const {
    expect(allocated != 0u);
    expect(allocated == freed);
  }
};

template <class T> struct counting_allocator {
  using value_type = T;
  allocations *counts;

  explicit counting_allocator(allocations &a) noexcept : counts(&a) {}

  template <class U>
  counting_allocator(const counting_allocator<U> &other) noexcept
      : counts(other.counts) {}

  bool operator==(const counting_allocator &) const noexcept = default;

  T *allocate(std::size_t n) {
    auto *p = std::allocator<T>{}.allocate(n);
    ++counts->allocated;
    return p;
  }

  void deallocate(T *p, std::size_t n) noexcept {
    ++counts->freed;
    std::allocator<T>{}.deallocate(p, n);
  }
};

// One outstanding join, with a single slot for its scheduled delivery.
struct join_queue {
  bool scheduled = false;
  std::function<void()> pending;
  int values = 0;
  int failures = 0;

  struct receiver {
    using receiver_concept = ex::receiver_tag;
    join_queue *queue;

    auto get_env() const noexcept {
      return ex::prop{ex::get_start_scheduler,
                      target_scheduler{delivery::value, &queue->scheduled,
                                       false, &queue->pending}};
    }
    void set_value() && noexcept { ++queue->values; }
    void set_stopped() && noexcept { ++queue->failures; }
    void set_error(contract_test::failure &&) && noexcept { ++queue->failures; }
  };

  auto connect(ex::counting_scope &scope) {
    return ex::connect(scope.join(), receiver{this});
  }

  void check(bool joined) {
    while (pending)
      std::exchange(pending, {})();

    expect(values == int(joined));
    expect(failures == 0);
  }
};

static_assert(ex::scheduler<target_scheduler>);

struct observation {
  std::stop_source stop;
  int calls = 0;
  int value = 0;
  delivery result = delivery::error;

  struct receiver {
    using receiver_concept = ex::receiver_tag;
    observation *out;

    auto get_env() const noexcept {
      return ex::prop{ex::get_stop_token, out->stop.get_token()};
    }
    void set_value(int value) && noexcept {
      ++out->calls;
      out->result = delivery::value;
      out->value = value;
    }
    template <class E> void set_error(E &&) && noexcept {
      ++out->calls;
      out->result = delivery::error;
    }
    void set_stopped() && noexcept {
      ++out->calls;
      out->result = delivery::stopped;
    }
  };

  void check(delivery expected) const {
    expect(calls == 1);
    expect(result == expected);
    if (expected == delivery::value)
      expect(value == 73);
  }
};

struct callback_gate {
  std::latch completed{1};
  std::latch resume{1};

  // Observe the release in instrumented code even when the library's
  // out-of-line wait returns the final counter value directly.
  static void wait(const std::latch &signal) noexcept {
    while (!signal.try_wait())
      signal.wait();
  }
};

struct controller {
  std::function<void(delivery)> signal;
  int connects = 0;
  int starts = 0;
  int registrations = 0;
  int stops = 0;
  int terminals = 0;
  int returns = 0;
  int destroyed = 0;
  bool synchronous = false;
  callback_gate *gate = nullptr;

  void complete(delivery result) noexcept {
    ++terminals;
    std::exchange(signal, {})(result);
    ++returns;
  }

  void check_running(int expected_stops) const {
    expect(connects == 1 && starts == 1 && registrations == 1);
    expect(stops == expected_stops);
    expect(terminals == 0 && destroyed == 0 && bool(signal));
  }

  void check_retired(int expected_stops) const {
    expect(stops == expected_stops);
    expect(terminals == 1 && returns == 1);
    expect(destroyed == 1 && !signal);
  }
};

struct on_stop {
  controller *control;
  void operator()() const noexcept {
    // Completion can destroy the operation and this callback. Only the
    // external controller and the test's gate survive that call.
    auto &c = *control;
    ++c.stops;
    if (c.synchronous)
      c.complete(delivery::stopped);
    if (c.gate) {
      c.gate->completed.count_down();
      callback_gate::wait(c.gate->resume);
    }
  }
};

struct connect_failure {};

struct child {
  using sender_concept = ex::sender_tag;
  controller *control;
  bool fail_connect;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int), ex::set_error_t(int),
                                     ex::set_stopped_t()>{};
  }

  template <class R>
  using callback =
      ex::stop_callback_for_t<ex::stop_token_of_t<ex::env_of_t<R>>, on_stop>;

  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    controller *control;
    R receiver;
    std::optional<callback<R>> registration;

    ~operation() { ++control->destroyed; }

    void start() & noexcept {
      ++control->starts;
      control->signal = [this](delivery result) noexcept {
        if (result == delivery::value)
          ex::set_value(std::move(receiver), 73);
        else if (result == delivery::error)
          ex::set_error(std::move(receiver), 19);
        else
          ex::set_stopped(std::move(receiver));
      };
      registration.emplace(ex::get_stop_token(ex::get_env(receiver)),
                           on_stop{control});
      ++control->registrations;
    }
  };

  template <class R> auto connect(R receiver) const {
    ++control->connects;
    if (fail_connect) {
      callback<R> registration(ex::get_stop_token(ex::get_env(receiver)),
                               on_stop{control});
      ++control->registrations;
      throw connect_failure{};
    }

    return operation<R>{control, std::move(receiver), {}};
  }
};

struct fixture {
  allocations memory;
  ex::counting_scope scope;
  join_queue queue;

  auto spawn(controller &control, bool fail = false) {
    return ex::spawn_future(
        child{&control, fail}, scope.get_token(),
        ex::prop{ex::get_allocator, counting_allocator<std::byte>{memory}});
  }
};

void cancel_observer(bool prior, delivery late) {
  fixture f;
  controller c;
  observation out;
  {
    auto observer = ex::connect(f.spawn(c), observation::receiver{&out});
    c.check_running(0);
    auto join = f.queue.connect(f.scope);
    ex::start(join);
    if (prior)
      out.stop.request_stop();
    ex::start(observer);
    if (!prior) {
      expect(out.calls == 0);
      c.check_running(0);
      out.stop.request_stop();
    }
    c.check_running(1);
    out.check(delivery::stopped);
    f.queue.check(false);

    c.complete(late);
    f.queue.check(true);
    expect(f.queue.scheduled);
  }

  out.check(delivery::stopped);
  c.check_retired(1);
  f.memory.check();
}

void two_children(bool first_finishes_first) {
  fixture f;
  controller a, b;
  observation first, second;
  {
    auto one = ex::connect(f.spawn(a), observation::receiver{&first});
    auto two = ex::connect(f.spawn(b), observation::receiver{&second});
    ex::start(one);
    ex::start(two);
    auto join = f.queue.connect(f.scope);
    ex::start(join);

    first.stop.request_stop();
    first.check(delivery::stopped);
    a.check_running(1);
    b.check_running(0);
    expect(second.calls == 0);
    f.queue.check(false);

    if (first_finishes_first)
      a.complete(delivery::stopped);
    else
      b.complete(delivery::value);
    f.queue.check(false);

    if (first_finishes_first)
      b.complete(delivery::value);
    else
      a.complete(delivery::stopped);
    f.queue.check(true);
  }

  first.check(delivery::stopped);
  second.check(delivery::value);
  a.check_retired(1);
  b.check_retired(0);
  f.memory.check();
}
} // namespace

int main() {
  using namespace boost::ut;

  "F1 stopped before observer start"_test = [] {
    cancel_observer(true, delivery::stopped);
  };
  "F2 late value"_test = [] { cancel_observer(false, delivery::value); };
  "F2 late error"_test = [] { cancel_observer(false, delivery::error); };

  "F3 observer stop after child completion returns"_test = [] {
    fixture f;
    controller c;
    observation out;
    {
      auto observer = ex::connect(f.spawn(c), observation::receiver{&out});
      ex::start(observer);
      auto join = f.queue.connect(f.scope);
      ex::start(join);
      f.queue.check(false);

      c.complete(delivery::value);
      expect(c.returns == 1);
      out.check(delivery::value);
      out.stop.request_stop();
      f.queue.check(true);
    }
    out.check(delivery::value);
    c.check_retired(0);
    f.memory.check();
  };

  "F4 active scope stop holds join after terminal delivery"_test = [] {
    fixture f;
    callback_gate gate;
    controller c;
    c.synchronous = true;
    c.gate = &gate;
    observation out;
    {
      auto observer = ex::connect(f.spawn(c), observation::receiver{&out});
      ex::start(observer);
      auto join = f.queue.connect(f.scope);
      ex::start(join);
      c.check_running(0);

      std::jthread request([&] { f.scope.request_stop(); });
      callback_gate::wait(gate.completed);
      // The requester is parked after the terminal call, before returning
      // from the callback. These latches also serialize queue access.
      expect(c.stops == 1 && c.returns == 1);
      out.check(delivery::stopped);
      f.queue.check(false);
      gate.resume.count_down();
      request.join();
      f.queue.check(true);
    }
    out.check(delivery::stopped);
    c.check_retired(1);
    f.memory.check();
  };

  "F5 dropping an unconsumed future keeps the child associated"_test = [] {
    fixture f;
    controller c;
    {
      auto future = f.spawn(c);
      c.check_running(0);
    }
    c.check_running(1);
    auto join = f.queue.connect(f.scope);
    ex::start(join);
    f.queue.check(false);
    c.complete(delivery::value);
    f.queue.check(true);
    c.check_retired(1);
    f.memory.check();
  };

  "F6 observer stop completes the child inside its callback"_test = [] {
    fixture f;
    controller c;
    c.synchronous = true;
    observation out;
    {
      auto observer = ex::connect(f.spawn(c), observation::receiver{&out});
      ex::start(observer);
      auto join = f.queue.connect(f.scope);
      ex::start(join);
      c.check_running(0);

      out.stop.request_stop();
      expect(c.returns == 1);
      out.check(delivery::stopped);
      f.scope.request_stop();
      f.queue.check(true);
    }
    out.check(delivery::stopped);
    c.check_retired(1);
    f.memory.check();
  };

  "F7 cancelling one observer leaves its sibling independent"_test = [] {
    two_children(true);
    two_children(false);
  };

  "F8 throwing child connect unwinds registration and allocation"_test = [] {
    fixture f;
    controller c;
    try {
      auto future = f.spawn(c, true);
      expect(false);
    } catch (const connect_failure &) {
      expect(c.connects == 1 && c.registrations == 1);
    }
    f.scope.request_stop();
    auto join = f.queue.connect(f.scope);
    ex::start(join);
    f.queue.check(true);
    expect(c.starts == 0 && c.stops == 0 && c.terminals == 0);
    f.memory.check();
  };
}
