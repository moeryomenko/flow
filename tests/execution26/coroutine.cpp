#include <sched-flow/execution26.hpp>

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <memory>
#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

namespace {

namespace ex = sched_flow::execution26;
namespace th = sched_flow::this_thread26;

struct await_int {
  int value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  int await_resume() const noexcept { return value; }
};

struct throwing_await {
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  int await_resume() const { throw 21; }
};

struct suspended {
  std::coroutine_handle<> *waiting;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> handle) const noexcept {
    *waiting = handle;
  }
  void await_resume() const noexcept {}
};

struct stop_awaiter {
  bool await_ready() const noexcept { return false; }
  template <class P>
  auto await_suspend(std::coroutine_handle<P> frame) const noexcept {
    return frame.promise().unhandled_stopped();
  }
  int await_resume() const noexcept { std::terminate(); }
};

struct stopped_awaitable {
  template <class P> stop_awaiter as_awaitable(P &) && noexcept { return {}; }
};

struct adl_awaitable {
  int value;
  friend await_int operator co_await(adl_awaitable source) noexcept {
    return {source.value};
  }
  template <class R> friend auto connect_awaitable(adl_awaitable, R receiver) {
    return ex::connect(ex::just(99), std::move(receiver));
  }
};

struct mixed_awaitable {
  await_int operator co_await() const & noexcept { return {-1}; }
  friend await_int operator co_await(mixed_awaitable &&) noexcept {
    return {42};
  }
};

struct ambiguous_awaitable {
  await_int operator co_await() && noexcept { return {-1}; }
  friend await_int operator co_await(ambiguous_awaitable &&) noexcept {
    return {-2};
  }
};

static_assert(ex::sender<await_int> && ex::sender<adl_awaitable>);
static_assert(!ex::sender<ambiguous_awaitable>);
#if defined(SCHED_FLOW_CHECK_CONSTEXPR) || defined(__cpp_constexpr_exceptions)
static_assert(ex::dependent_sender<stopped_awaitable>);
#endif
static_assert(
    std::same_as<ex::completion_signatures_of_t<await_int, ex::env<>>,
                 ex::completion_signatures<ex::set_value_t(int),
                                           ex::set_error_t(std::exception_ptr),
                                           ex::set_stopped_t()>>);

struct output {
  unsigned calls = 0;
  int value = 0;
  bool stopped = false;
  bool error = false;
  void *owner = nullptr;
  void (*retire)(void *) noexcept = nullptr;

  void finish() noexcept {
    ++calls;

    retire(owner);
  }
};

struct retiring_receiver {
  using receiver_concept = ex::receiver_tag;
  output *result;

  auto get_env() const noexcept {
    return ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}};
  }
  void set_value() && noexcept { result->finish(); }
  void set_value(int value) && noexcept {
    result->value = value;
    result->finish();
  }
  void set_stopped() && noexcept {
    result->stopped = true;
    result->finish();
  }
  void set_error(std::exception_ptr) && noexcept {
    result->error = true;
    result->finish();
  }
};

struct stop_retiring_receiver : retiring_receiver {
  std::stop_token stop;

  auto get_env() const noexcept {
    return ex::env{retiring_receiver::get_env(),
                   ex::prop{ex::get_stop_token, stop}};
  }
};

template <class S> auto observe(S &&source, output &result) {
  using Operation = ex::connect_result_t<S, retiring_receiver>;

  return std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
    return ex::connect(std::forward<S>(source), retiring_receiver{&result});
  }});
}

template <class Owner> void start_owned(Owner &operation, output &result) {
  result.owner = &operation;
  result.retire = [](void *owner) noexcept {
    static_cast<Owner *>(owner)->reset();
  };
  ex::start(*operation);
}

bool connect_awaitables() {
  output value;
  auto immediate = observe(adl_awaitable{42}, value);
  start_owned(immediate, value);

  output quiet;

  std::coroutine_handle<> handle;
  auto pending = observe(suspended{&handle}, quiet);
  start_owned(pending, quiet);

  if (quiet.calls != 0 || !handle) {
    return false;
  }

  handle.resume();

  output error;
  auto throwing = observe(throwing_await{}, error);
  start_owned(throwing, error);

  output stopped;
  auto cancelled = observe(stopped_awaitable{}, stopped);
  start_owned(cancelled, stopped);

  return !immediate && !pending && !throwing && !cancelled &&
         value.calls == 1 && value.value == 42 && quiet.calls == 1 &&
         error.calls == 1 && error.error && stopped.calls == 1 &&
         stopped.stopped;
}

struct inline_task_environment {
  using start_scheduler_type = ex::inline_scheduler;
};

ex::task<int> calculate() {
  const auto [v, increment] = co_await ex::just(40, 2);
  co_return v + increment;
}

ex::task<void, inline_task_environment> throw_from_task() {
  co_await ex::just_error(19);
}

ex::task<int, inline_task_environment> stop_from_task() {
  co_await ex::just_stopped();
  co_return -1;
}

struct errors_environment : inline_task_environment {
  using error_types = ex::completion_signatures<ex::set_error_t(int)>;
};

ex::task<int, errors_environment> typed_failure() {
  co_yield ex::with_error{19};
  co_return -1;
}

struct record_lifetime {
  bool *destroyed;
  ~record_lifetime() { *destroyed = true; }
};

ex::task<int> migrate(ex::run_loop &other, std::thread::id origin,
                      bool &destroyed) {
  record_lifetime lifetime{&destroyed};

  const auto child_agent =
      co_await (ex::schedule(other.get_scheduler()) |
                ex::then([]() noexcept { return std::this_thread::get_id(); }));

  co_return child_agent != origin &&std::this_thread::get_id() == origin ? 42
                                                                         : -1;
}

bool tasks() {
  const auto result = th::sync_wait(calculate());

  bool caught = false;
  try {
    static_cast<void>(th::sync_wait(throw_from_task()));
  } catch (int error) {
    caught = error == 19;
  }

  const auto cancelled = th::sync_wait(stop_from_task());
  const auto typed = th::sync_wait(
      typed_failure() | ex::upon_error([](int v) noexcept { return v; }));

  ex::run_loop worker;
  std::thread drive([&] { worker.run(); });

  bool destroyed = false;
  const auto returned =
      th::sync_wait(migrate(worker, std::this_thread::get_id(), destroyed));
  worker.finish();

  drive.join();

  return result && std::get<0>(*result) == 42 && caught && !cancelled &&
         typed && std::get<0>(*typed) == 19 && returned &&
         std::get<0>(*returned) == 42 && destroyed;
}

struct mutable_scheduler {
  using scheduler_concept = ex::scheduler_tag;

  struct leaf {
    using sender_concept = ex::sender_tag;
    auto get_env() const noexcept -> mutable_scheduler;
    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      return ex::completion_signatures<ex::set_value_t()>{};
    }
    template <class R> auto connect(R receiver) const noexcept {
      return ex::connect(ex::just(), std::move(receiver));
    }
  };

  leaf schedule() noexcept { return {}; }
  bool operator==(const mutable_scheduler &) const noexcept = default;
  mutable_scheduler
  query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return *this;
  }
  ex::forward_progress_guarantee
  query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
};

auto mutable_scheduler::leaf::get_env() const noexcept -> mutable_scheduler {
  return {};
}

bool task_scheduler() {
  ex::run_loop loop;
  ex::task_scheduler scheduler(loop.get_scheduler());
  ex::task_scheduler same(loop.get_scheduler());

  ex::task_scheduler other(ex::inline_scheduler{});

  ex::task_scheduler mutable_schedule(mutable_scheduler{});

  static_assert(ex::scheduler<ex::task_scheduler>);

  const auto source = ex::schedule(scheduler);
  if (!(scheduler == same) || !(scheduler == loop.get_scheduler()) ||
      scheduler == other ||
      ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(source)) !=
          scheduler ||
      !th::sync_wait(ex::schedule(mutable_schedule))) {
    return false;
  }

  std::thread drive([&] { loop.run(); });

  const auto scheduled = th::sync_wait(
      source | ex::then([]() noexcept { return std::this_thread::get_id(); }));

  const auto driver = drive.get_id();

  loop.finish();

  drive.join();

  return scheduled && std::get<0>(*scheduled) == driver;
}

ex::task<void, inline_task_environment> check_stop(ex::run_loop &loop) {
  co_await ex::schedule(loop.get_scheduler());
}

bool forwarded_stop() {
  ex::run_loop loop;

  std::stop_source stop;

  output result;

  using Operation =
      ex::connect_result_t<decltype(check_stop(loop)), stop_retiring_receiver>;

  auto owner = std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
    return ex::connect(check_stop(loop),
                       stop_retiring_receiver{{&result}, stop.get_token()});
  }});
  start_owned(owner, result);

  const bool pending = result.calls == 0;

  stop.request_stop();

  loop.finish();
  loop.run();

  return pending && !owner && result.calls == 1 && result.stopped;
}

struct adapted_sender {
  using sender_concept = ex::sender_tag;
  int value;

  struct increment {
    auto operator()(adapted_sender source) const noexcept {
      return ex::starts_on(ex::inline_scheduler{}, ex::just(source.value + 1));
    }
  };

  auto get_env() const noexcept {
    return ex::prop{ex::get_await_completion_adaptor, increment{}};
  }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }

  template <class R> auto connect(R receiver) const {
    return ex::connect(ex::just(value), std::move(receiver));
  }
};

struct manual_coroutine {
  struct promise_type : ex::with_awaitable_senders<promise_type> {
    auto get_return_object() noexcept {
      return manual_coroutine{
          std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() const noexcept { return {}; }
    std::suspend_always final_suspend() const noexcept { return {}; }
    void return_void() const noexcept {}
    [[noreturn]] void unhandled_exception() const noexcept { std::terminate(); }
  };
  std::coroutine_handle<promise_type> frame;
  ~manual_coroutine() { frame.destroy(); }
};

manual_coroutine custom_await(int &result) {
  result = co_await adapted_sender{41};
}

manual_coroutine native_mixed_await(int &result) {
  result = co_await mixed_awaitable{};
}

bool await_completion_adaptation() {
  int result = 0;
  auto coroutine = custom_await(result);

  coroutine.frame.resume();
  if (!coroutine.frame.done() || result != 42) {
    return false;
  }

  result = 0;
  auto mixed = native_mixed_await(result);

  mixed.frame.resume();

  return mixed.frame.done() && result == 42;
}

struct frame_counts {
  unsigned allocated = 0;
  unsigned deallocated = 0;
};

template <class T> struct frame_allocator {
  using value_type = T;
  frame_counts *counts;

  template <class U> friend struct frame_allocator;

  explicit frame_allocator(frame_counts &record) noexcept : counts(&record) {}
  template <class U>
  frame_allocator(const frame_allocator<U> &other) noexcept
      : counts(other.counts) {}

  bool operator==(const frame_allocator &) const noexcept = default;
  T *allocate(std::size_t n) {
    ++counts->allocated;
    return std::allocator<T>{}.allocate(n);
  }
  void deallocate(T *memory, std::size_t n) noexcept {
    ++counts->deallocated;
    std::allocator<T>{}.deallocate(memory, n);
  }
};

ex::task<int, inline_task_environment>
allocated_task(std::allocator_arg_t, frame_allocator<std::byte>, int value) {
  co_return value;
}

bool coroutine_frame_allocation() {
  frame_counts counts;
  auto work = allocated_task(std::allocator_arg,
                             frame_allocator<std::byte>(counts), 42);

  const bool created = counts.allocated == 1 && counts.deallocated == 0;

  auto result =
      th::sync_wait(std::move(work) | ex::then([&](int value) noexcept {
                      return counts.deallocated == 1 ? value : -1;
                    }));

  return created && result && std::get<0>(*result) == 42 &&
         counts.deallocated == 1;
}

} // namespace

int main() {
  return ex::dependent_sender<stopped_awaitable> && connect_awaitables() &&
                 tasks() && task_scheduler() && forwarded_stop() &&
                 await_completion_adaptation() && coroutine_frame_allocation()
             ? 0
             : 1;
}
