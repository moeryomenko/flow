#include <flow/execution.hpp>

#include "custom-stop.hpp"
#include "coroutine-unwind.hpp"

#include <array>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <memory>
#include <stop_token>
#include <thread>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

// Escape task storage to a separate translation unit. This prevents the
// tested builds from eliding the allocator accounting below.
void observe_task_storage(const void *) noexcept;
flow::execution::task_scheduler make_inline_task_scheduler();
flow::execution::task_scheduler
    pass_task_scheduler(flow::execution::task_scheduler);

namespace {

namespace ex = flow::execution;
namespace th = flow::execution;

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

struct await_long {
  long value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  long await_resume() const noexcept { return value; }
};

struct mixed_adl_wins {
  await_int operator co_await() const & noexcept { return {-1}; }
  friend await_long operator co_await(mixed_adl_wins &&) noexcept {
    return {42L};
  }
};

struct mixed_member_wins {
  await_int operator co_await() && noexcept { return {43}; }
  [[maybe_unused]] friend await_long
  operator co_await(const mixed_member_wins &) noexcept {
    return {-1L};
  }
};

// Share the chosen operation between the native and explicit paths.
struct explicit_mixed_awaitable {
  static await_long chosen() noexcept { return {42L}; }
  await_int operator co_await() const & noexcept { return {-1}; }
  [[maybe_unused]] friend await_long
  operator co_await(explicit_mixed_awaitable &&) noexcept {
    return chosen();
  }
  template <class P> await_long as_awaitable(P &) && noexcept {
    return chosen();
  }
};

struct ambiguous_awaitable {
  await_int operator co_await() && noexcept { return {-1}; }
  [[maybe_unused]] friend await_int
  operator co_await(ambiguous_awaitable &&) noexcept {
    return {-2};
  }
};

static_assert(ex::sender<await_int> && ex::sender<adl_awaitable>);
static_assert(!ex::sender<ambiguous_awaitable>);

template <class S, class... E>
concept has_signatures =
    requires { typename ex::completion_signatures_of_t<S, E...>; };

// A by-value non-member ties with the member. Failure to copy an
// lvalue does not make the xvalue overload a reference parameter.
struct by_value_tie {
  by_value_tie() = default;
  by_value_tie(const by_value_tie &) = delete;
  by_value_tie(by_value_tie &&) = default;
  await_int operator co_await() const & noexcept { return {-1}; }
  [[maybe_unused]] friend await_long operator co_await(by_value_tie) {
    return {-2};
  }
};
static_assert(!ex::sender<by_value_tie>);
static_assert(!ex::sender_in<by_value_tie, ex::env<>>);
static_assert(!has_signatures<by_value_tie, ex::env<>>);
static_assert(!ex::sender_in<by_value_tie>);
static_assert(ex::sender<mixed_adl_wins>);
static_assert(ex::sender_in<mixed_adl_wins, ex::env<>>);
static_assert(ex::sender_in<mixed_adl_wins>);
static_assert(!ex::sender_in<ambiguous_awaitable, ex::env<>>);
static_assert(!ex::sender_in<ambiguous_awaitable>);
static_assert(!has_signatures<ambiguous_awaitable, ex::env<>>);
static_assert(!has_signatures<ambiguous_awaitable>);
static_assert(ex::sender<mixed_member_wins>);
static_assert(ex::sender_in<mixed_member_wins, ex::env<>>);
static_assert(ex::sender_in<mixed_member_wins>);
static_assert(ex::sender_in<explicit_mixed_awaitable, ex::env<>>);
static_assert(has_signatures<explicit_mixed_awaitable>);

template <class Value>
using await_signatures =
    ex::completion_signatures<ex::set_value_t(Value),
                              ex::set_error_t(std::exception_ptr),
                              ex::set_stopped_t()>;
static_assert(std::same_as<ex::completion_signatures_of_t<mixed_adl_wins>,
                           await_signatures<long>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<mixed_adl_wins, ex::env<>>,
                 await_signatures<long>>);
static_assert(std::same_as<ex::completion_signatures_of_t<mixed_member_wins>,
                           await_signatures<int>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<mixed_member_wins, ex::env<>>,
                 await_signatures<int>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<explicit_mixed_awaitable>,
                 await_signatures<long>>);
static_assert(
    std::same_as<
        ex::completion_signatures_of_t<explicit_mixed_awaitable, ex::env<>>,
        await_signatures<long>>);
#if defined(FLOW_CHECK_CONSTEXPR) || defined(__cpp_constexpr_exceptions) ||    \
    !defined(FLOW_EXECUTION_STRICT_CXX26)
static_assert(ex::dependent_sender<stopped_awaitable>);
static_assert(!ex::dependent_sender<explicit_mixed_awaitable>);
#endif
static_assert(
    std::same_as<ex::completion_signatures_of_t<await_int, ex::env<>>,
                 ex::completion_signatures<ex::set_value_t(int),
                                           ex::set_error_t(std::exception_ptr),
                                           ex::set_stopped_t()>>);

template <class Value, class Environment = ex::env<>>
struct exact_await_receiver {
  using receiver_concept = ex::receiver_tag;
  long *value;
  unsigned *calls;
  Environment environment;

  Environment get_env() const noexcept { return environment; }
  template <std::same_as<Value> T> void set_value(T &&result) && noexcept {
    *value = result;
    ++*calls;
  }
  void set_error(const std::exception_ptr &) && noexcept { ++*calls; }
  void set_stopped() && noexcept { ++*calls; }
};

template <class S, class R>
concept await_connects = requires { typename ex::connect_result_t<S, R>; };

static_assert(ex::detail::receiver_of<exact_await_receiver<long>,
                                      await_signatures<long>>);
static_assert(!ex::detail::receiver_of<exact_await_receiver<int>,
                                       await_signatures<long>>);
static_assert(await_connects<mixed_adl_wins, exact_await_receiver<long>>);
static_assert(!await_connects<mixed_adl_wins, exact_await_receiver<int>>);
static_assert(!await_connects<by_value_tie, exact_await_receiver<long>>);
static_assert(await_connects<mixed_member_wins, exact_await_receiver<int>>);
static_assert(!await_connects<mixed_member_wins, exact_await_receiver<long>>);
static_assert(!await_connects<ambiguous_awaitable, exact_await_receiver<int>>);
static_assert(
    await_connects<explicit_mixed_awaitable, exact_await_receiver<long>>);
static_assert(
    !await_connects<explicit_mixed_awaitable, exact_await_receiver<int>>);

struct alternate_await_env {};

struct environment_awaitable {
  template <class P> auto as_awaitable(P &promise) && noexcept {
    if constexpr (std::same_as<std::remove_cvref_t<decltype(promise.get_env())>,
                               alternate_await_env>) {
      return await_int{43};
    } else {
      return await_long{42L};
    }
  }
};

static_assert(std::same_as<ex::completion_signatures_of_t<environment_awaitable,
                                                          alternate_await_env>,
                           await_signatures<int>>);
static_assert(std::same_as<
              ex::completion_signatures_of_t<environment_awaitable, ex::env<>>,
              await_signatures<long>>);

template <class Promise> struct delayed_long_awaiter {
  struct not_ready {
    explicit operator bool() const noexcept { return false; }
  };

  std::unique_ptr<long> value;
  std::coroutine_handle<> *waiting;

  not_ready await_ready() & noexcept { return {}; }
  bool await_suspend(std::coroutine_handle<Promise> handle) & noexcept {
    *waiting = handle;

    return true;
  }
  long await_resume() & noexcept { return *value; }
};

struct delayed_long {
  std::unique_ptr<long> value;
  std::coroutine_handle<> *waiting;

  template <class P> auto as_awaitable(P &) && noexcept {
    return delayed_long_awaiter<P>{std::move(value), waiting};
  }
};

static_assert(
    std::same_as<ex::completion_signatures_of_t<delayed_long, ex::env<>>,
                 await_signatures<long>>);

template <class Reference> struct reference_awaiter {
  int *value;

  bool await_ready() & noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) & noexcept {}
  Reference await_resume() & noexcept { return static_cast<Reference>(*value); }
};

static_assert(
    std::same_as<
        ex::completion_signatures_of_t<reference_awaiter<int &>, ex::env<>>,
        await_signatures<int &>>);
static_assert(
    std::same_as<
        ex::completion_signatures_of_t<reference_awaiter<int &&>, ex::env<>>,
        await_signatures<int &&>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<suspended, ex::env<>>,
                 ex::completion_signatures<ex::set_value_t(),
                                           ex::set_error_t(std::exception_ptr),
                                           ex::set_stopped_t()>>);

bool connect_explicit_awaiters() {
  long value = 0;

  unsigned calls = 0;
  auto adl =
      ex::connect(mixed_adl_wins{},
                  exact_await_receiver<long>{&value, &calls, ex::env<>{}});
  ex::start(adl);

  if (value != 42 || calls != 1)
    return false;

  value = 0;
  calls = 0;
  auto native =
      ex::connect(mixed_member_wins{},
                  exact_await_receiver<int>{&value, &calls, ex::env<>{}});
  ex::start(native);

  if (value != 43 || calls != 1)
    return false;

  value = 0;
  calls = 0;
  auto selected =
      ex::connect(explicit_mixed_awaitable{},
                  exact_await_receiver<long>{&value, &calls, ex::env<>{}});
  ex::start(selected);

  if (value != 42L || calls != 1) {
    return false;
  }

  auto environment_selected = ex::connect(
      environment_awaitable{}, exact_await_receiver<int, alternate_await_env>{
                                   &value, &calls, alternate_await_env{}});
  ex::start(environment_selected);

  if (value != 43 || calls != 2) {
    return false;
  }

  std::coroutine_handle<> waiting;
  auto pending =
      ex::connect(delayed_long{std::make_unique<long>(44L), &waiting},
                  exact_await_receiver<long>{&value, &calls, ex::env<>{}});
  ex::start(pending);

  if (!waiting || calls != 2) {
    return false;
  }

  waiting.resume();

  if (value != 44L || calls != 3) {
    return false;
  }

  int referent = 45;
  auto lref = th::sync_wait(
      ex::then(reference_awaiter<int &>{&referent},
               [&](int &result) noexcept { return &result == &referent; }));
  auto rref = th::sync_wait(
      ex::then(reference_awaiter<int &&>{&referent},
               [&](int &&result) noexcept { return &result == &referent; }));

  return lref && std::get<0>(*lref) && rref && std::get<0>(*rref);
}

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

  auto mutable_schedule =
      pass_task_scheduler(ex::task_scheduler(mutable_scheduler{}));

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

struct environment_selected_bulk_source {
  using sender_concept = ex::sender_tag;
  int *value;
  ex::task_scheduler scheduler;

  struct attributes {
    ex::task_scheduler scheduler;
    auto query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
      return scheduler;
    }

    auto query(ex::get_completion_scheduler_t<ex::set_value_t>,
               const auto &) const noexcept {
      return ex::inline_scheduler{};
    }
  };

  attributes get_env() const noexcept { return {scheduler}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int &)>{};
  }

  template <class R> auto connect(R &&receiver) const {
    return ex::connect(
        ex::then(ex::just(value),
                 [](int *stored) noexcept -> int & { return *stored; }),
        std::forward<R>(receiver));
  }
};

bool task_scheduler_bulk() {
  const auto scheduler = make_inline_task_scheduler();
  auto source = ex::schedule(scheduler);

  std::array<unsigned, 7> visits{};
  auto chunked =
      ex::bulk_chunked(source, std::execution::seq, visits.size(),
                       [&](std::size_t begin, std::size_t end) noexcept {
                         for (auto index = begin; index < end; ++index) {
                           ++visits[index];
                         }
                       });

  static_assert(
      std::same_as<
          ex::completion_signatures_of_t<decltype(chunked)>,
          ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t(),
                                    ex::set_error_t(std::exception_ptr)>>);

  auto specialized = ex::transform_sender(std::move(chunked), ex::env<>{});

  static_assert(!std::same_as<decltype(specialized), decltype(chunked)>);

  static_assert(
      std::same_as<ex::completion_signatures_of_t<decltype(chunked), ex::env<>>,
                   ex::completion_signatures<
                       ex::set_value_t(), ex::set_error_t(std::exception_ptr),
                       ex::set_stopped_t()>>);

  if (!th::sync_wait(std::move(specialized)) ||
      visits != std::array{1u, 1u, 1u, 1u, 1u, 1u, 1u}) {
    return false;
  }

  auto unchunked =
      ex::bulk_unchunked(source, std::execution::par, visits.size(),
                         [&](std::size_t index) noexcept { ++visits[index]; });
  if (!th::sync_wait(std::move(unchunked)) ||
      visits != std::array{2u, 2u, 2u, 2u, 2u, 2u, 2u}) {
    return false;
  }

  int original = 40;
  auto borrowed =
      source | ex::then([&]() noexcept -> int & { return original; });

  auto copied = th::sync_wait(
      ex::bulk_unchunked(std::move(borrowed), std::execution::par, 2,
                         [](int, int &value) noexcept { ++value; }));
  if (!copied || std::get<0>(*copied) != 42 || original != 40) {
    return false;
  }

  auto selected = ex::bulk_unchunked(
      environment_selected_bulk_source{&original, scheduler},
      std::execution::par, 1, [](int, int &value) noexcept { ++value; });
#if defined(FLOW_CHECK_CONSTEXPR) || defined(__cpp_constexpr_exceptions) ||    \
    !defined(FLOW_EXECUTION_STRICT_CXX26)
  static_assert(ex::dependent_sender<decltype(selected)>);
#endif
  static_assert(std::same_as<
                ex::completion_signatures_of_t<decltype(selected), ex::env<>>,
                ex::completion_signatures<ex::set_value_t(int &)>>);

  auto forwarded = th::sync_wait(std::move(selected));
  if (!forwarded || std::get<0>(*forwarded) != 41 || original != 41) {
    return false;
  }

  std::unique_ptr<int> noncopyable;
  auto noncopyable_child =
      source | ex::then([&]() noexcept -> std::unique_ptr<int> & {
        return noncopyable;
      });
  auto invalid_bulk =
      ex::bulk_unchunked(std::move(noncopyable_child), std::execution::par, 1,
                         [](int, std::unique_ptr<int> &) noexcept {});

  static_assert(!ex::sender_in<decltype(invalid_bulk), ex::env<>>);

  unsigned unexpected = 0;
  if (!th::sync_wait(
          ex::bulk_chunked(source, std::execution::par, 0,
                           [&](int, int) noexcept { ++unexpected; })) ||
      unexpected != 0) {
    return false;
  }

  try {
    static_cast<void>(th::sync_wait(
        ex::bulk(source, std::execution::par, 1, [](int) { throw 19; })));
  } catch (int error) {
    return error == 19;
  }

  return false;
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

struct custom_task_environment : inline_task_environment {
  using stop_source_type = execution_test::custom_stop_source;
};

ex::task<int, custom_task_environment> inspect_custom_stop() {
  const auto token = co_await ex::read_env(ex::get_stop_token);
  co_return token.stop_possible() ? (token.stop_requested() ? 2 : 1) : 0;
}

struct stop_during_await {
  using sender_concept = ex::sender_tag;
  using promise_type = ex::task<void, custom_task_environment>::promise_type;

  struct notify_stop {
    std::coroutine_handle<promise_type> frame;

    void operator()() const noexcept {
      auto active = frame;
      active.promise().unhandled_stopped();
    }
  };

  struct stopped_awaiter {
    execution_test::custom_stop_token token;
    std::optional<execution_test::custom_stop_callback<notify_stop>> callback;

    bool await_ready() const noexcept { return false; }
    void await_suspend(decltype(notify_stop::frame) frame) {
      callback.emplace(std::move(token), notify_stop{frame});
    }
    void await_resume() const noexcept { std::terminate(); }
  };

  auto as_awaitable(promise_type &promise) const noexcept {
    return stopped_awaiter{ex::get_stop_token(ex::get_env(promise)), {}};
  }
};

ex::task<void, custom_task_environment> stop_from_custom_callback() {
  co_await stop_during_await{};
}

template <class Token> struct token_retiring_receiver : retiring_receiver {
  Token token;
  auto get_env() const noexcept {
    return ex::env{retiring_receiver::get_env(),
                   ex::prop{ex::get_stop_token, token}};
  }
};

bool custom_stop() {
  namespace fixture = execution_test;

  const auto inactive = th::sync_wait(inspect_custom_stop());
  if (!inactive || std::get<0>(*inactive) != 0) {
    return false;
  }

  std::stop_source source;
  fixture::stop_observation registration{0, 0, &source};
  const fixture::custom_stop_token token(source.get_token(), &registration);

  output direct;

  auto first = inspect_custom_stop() | ex::then([&](int state) noexcept {
                 return registration.registrations == 0 ? state : -1;
               });

  using Target = token_retiring_receiver<fixture::custom_stop_token>;

  using Operation = ex::connect_result_t<decltype(first), Target>;

  auto owner = std::make_unique<Operation>(ex::detail::emplace_operation{
      [&] { return ex::connect(std::move(first), Target{{&direct}, token}); }});

  start_owned(owner, direct);
  if (owner || direct.calls != 1 || direct.value != 1 ||
      source.stop_requested()) {
    return false;
  }

  ex::run_loop loop;
  ex::task_scheduler scheduler(loop.get_scheduler());

  output stopped;

  auto work = ex::schedule(scheduler);

  using ScheduleOp = ex::connect_result_t<decltype(work), Target>;

  auto scheduled = std::make_unique<ScheduleOp>(ex::detail::emplace_operation{
      [&] { return ex::connect(std::move(work), Target{{&stopped}, token}); }});

  if (registration.registrations != 1 || !source.stop_requested()) {
    return false;
  }

  start_owned(scheduled, stopped);

  loop.finish();
  loop.run();

  if (scheduled || stopped.calls != 1 || !stopped.stopped ||
      registration.retirements != 1) {
    return false;
  }

  std::stop_source foreign;

  output cancelled;

  using Foreign = token_retiring_receiver<std::stop_token>;

  using TaskOp =
      ex::connect_result_t<decltype(stop_from_custom_callback()), Foreign>;

  auto suspended = std::make_unique<TaskOp>(ex::detail::emplace_operation{[&] {
    return ex::connect(stop_from_custom_callback(),
                       Foreign{{&cancelled}, foreign.get_token()});
  }});
  start_owned(suspended, cancelled);

  if (cancelled.calls != 0) {
    return false;
  }

  return foreign.request_stop() && !suspended && cancelled.calls == 1 &&
         cancelled.stopped;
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

struct category_awaitable {
  await_int operator co_await(this category_awaitable &&) noexcept {
    return {46};
  }
  friend await_long operator co_await(category_awaitable &) noexcept {
    return {47L};
  }
  friend await_long operator co_await(const category_awaitable &) noexcept {
    return {48L};
  }
};

struct lvalue_connection_awaitable {
  await_long operator co_await() & noexcept { return {47L}; }
  await_int operator co_await() && noexcept { return {46}; }
};

static_assert(std::same_as<ex::completion_signatures_of_t<
                               lvalue_connection_awaitable &, ex::env<>>,
                           await_signatures<long>>);
static_assert(
    ex::detail::receiver_of<retiring_receiver, await_signatures<long>>);
static_assert(
    ex::detail::receiver_of<retiring_receiver, await_signatures<int>>);
static_assert(
    !await_connects<lvalue_connection_awaitable &, exact_await_receiver<long>>);
static_assert(
    !await_connects<lvalue_connection_awaitable &, retiring_receiver>);
static_assert(
    await_connects<lvalue_connection_awaitable, exact_await_receiver<int>>);

struct await_promise {};

static_assert(std::invocable<ex::as_awaitable_t, int, await_promise &>);
static_assert(!std::invocable<ex::as_awaitable_t, int, await_promise>);

struct promise_category_awaitable {
  template <class P>
    requires(!std::same_as<P, manual_coroutine::promise_type>)
  auto as_awaitable(P &promise) && noexcept {
    if constexpr (std::is_reference_v<decltype(ex::get_env(promise))>) {
      return await_long{52L};
    } else {
      return await_int{51};
    }
  }
};

static_assert(
    std::same_as<
        ex::completion_signatures_of_t<promise_category_awaitable, ex::env<>>,
        await_signatures<long>>);
static_assert(
    !await_connects<promise_category_awaitable, exact_await_receiver<long>>);
static_assert(!await_connects<promise_category_awaitable, retiring_receiver>);
static_assert(!ex::detail::adapt_awaited_sender<
              promise_category_awaitable, manual_coroutine::promise_type>);
static_assert(ex::detail::select_awaiter<promise_category_awaitable,
                                         manual_coroutine::promise_type>() ==
              ex::detail::await_path::mismatched_completion);

struct declared_promise_awaitable : promise_category_awaitable {
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return await_signatures<int>{};
  }
};

static_assert(
    std::same_as<
        ex::completion_signatures_of_t<declared_promise_awaitable, ex::env<>>,
        await_signatures<int>>);
static_assert(
    await_connects<declared_promise_awaitable, exact_await_receiver<int>>);

template <bool Ambiguous> struct mixed_sender {
  using sender_concept = ex::sender_tag;

  await_int operator co_await() && noexcept
    requires Ambiguous
  {
    return {-1};
  }
  await_int operator co_await() const & noexcept
    requires(!Ambiguous)
  {
    return {-1};
  }
  friend await_int operator co_await(mixed_sender &&) noexcept { return {-2}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(long)>{};
  }

  template <class R> auto connect(R receiver) && {
    return ex::connect(ex::just(49L), std::move(receiver));
  }
};

struct customized_mixed_sender : mixed_sender<false> {
  template <class P> await_int as_awaitable(P &) && noexcept { return {50}; }
};

using mixed_sender_signatures =
    ex::completion_signatures<ex::set_value_t(long)>;
static_assert(
    std::same_as<ex::completion_signatures_of_t<customized_mixed_sender>,
                 mixed_sender_signatures>);
static_assert(
    std::same_as<
        ex::completion_signatures_of_t<customized_mixed_sender, ex::env<>>,
        mixed_sender_signatures>);

manual_coroutine custom_await(int &result) {
  result = co_await adapted_sender{41};
}

manual_coroutine native_mixed_await(int &result) {
  result = co_await mixed_awaitable{};
}

struct mixed_results {
  long adl = 0;
  int member = 0;
};

manual_coroutine native_mixed_types(mixed_results &results) {
  decltype(auto) a = co_await mixed_adl_wins{};

  decltype(auto) m = co_await mixed_member_wins{};

  static_assert(std::same_as<decltype(a), long>);

  static_assert(std::same_as<decltype(m), int>);

  results.adl = a;
  results.member = m;
}

manual_coroutine native_operand_categories(bool &matched) {
  category_awaitable source;

  const category_awaitable const_source;

  decltype(auto) lvalue = co_await source;

  decltype(auto) const_lvalue = co_await const_source;

  decltype(auto) xvalue = co_await static_cast<category_awaitable &&>(source);

  decltype(auto) prvalue = co_await category_awaitable{};

  static_assert(std::same_as<decltype(lvalue), long>);

  static_assert(std::same_as<decltype(const_lvalue), long>);

  static_assert(std::same_as<decltype(xvalue), int>);

  static_assert(std::same_as<decltype(prvalue), int>);

  matched =
      lvalue == 47L && const_lvalue == 48L && xvalue == 46 && prvalue == 46;
}

manual_coroutine mixed_sender_adaptation(bool &matched) {
  decltype(auto) valid_native = co_await mixed_sender<false>{};

  decltype(auto) ambiguous_native = co_await mixed_sender<true>{};

  decltype(auto) customized = co_await customized_mixed_sender{};

  static_assert(std::same_as<decltype(valid_native), long>);

  static_assert(std::same_as<decltype(ambiguous_native), long>);

  static_assert(std::same_as<decltype(customized), int>);

  matched = valid_native == 49L && ambiguous_native == 49L && customized == 50;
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
  if (!mixed.frame.done() || result != 42) {
    return false;
  }

  mixed_results winners;
  auto typed = native_mixed_types(winners);

  typed.frame.resume();
  if (!typed.frame.done() || winners.adl != 42L || winners.member != 43) {
    return false;
  }

  bool categories_match = false;
  auto categories = native_operand_categories(categories_match);

  categories.frame.resume();

  bool adaptation_matches = false;
  auto adaptation = mixed_sender_adaptation(adaptation_matches);

  adaptation.frame.resume();

  auto explicit_result = th::sync_wait(explicit_mixed_awaitable{});
  auto declared_result = th::sync_wait(declared_promise_awaitable{});

  return categories.frame.done() && categories_match &&
         adaptation.frame.done() && adaptation_matches && explicit_result &&
         std::get<0>(*explicit_result) == 42L && declared_result &&
         std::get<0>(*declared_result) == 51;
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

struct failing_allocator_state {
  frame_counts counts;
  bool fail_copy = false;
};

template <class T> struct failing_frame_allocator {
  using value_type = T;
  failing_allocator_state *state;

  explicit failing_frame_allocator(failing_allocator_state &record) noexcept
      : state(&record) {}
  template <class U>
  failing_frame_allocator(const failing_frame_allocator<U> &other) noexcept
      : state(other.state) {}
  failing_frame_allocator(const failing_frame_allocator &other)
      : state(other.state) {
    if (state->fail_copy)
      throw std::runtime_error("allocator copy");
  }
  T *allocate(std::size_t n) {
    auto *memory = std::allocator<T>{}.allocate(n);
    ++state->counts.allocated;
    state->fail_copy = true;

    return memory;
  }
  void deallocate(T *memory, std::size_t n) noexcept {
    ++state->counts.deallocated;
    std::allocator<T>{}.deallocate(memory, n);
  }
};

bool coroutine_frame_allocation_failure() {
  failing_allocator_state state;

  try {
    static_cast<void>(ex::detail::task_frame::allocate(
        64, failing_frame_allocator<std::byte>(state)));
  } catch (const std::runtime_error &) {
    return state.counts.allocated == 1 && state.counts.deallocated == 1;
  }

  return false;
}

ex::task<int, inline_task_environment>
allocated_task(std::allocator_arg_t, frame_allocator<std::byte>, int value) {
  co_return value;
}

bool coroutine_argument_unwind() {
  coroutine_unwind_test::counts counts;

  coroutine_unwind_test::throwing_move argument;

  try {
    auto work = coroutine_unwind_test::make_task(
        std::allocator_arg, coroutine_unwind_test::allocator<std::byte>(counts),
        argument);
    static_cast<void>(work);
  } catch (const std::runtime_error &) {
    return counts.allocated == 1 && counts.deallocated == 1;
  }

  return false;
}

bool coroutine_frame_allocation() {
  frame_counts counts;
  auto work = allocated_task(std::allocator_arg,
                             frame_allocator<std::byte>(counts), 42);
  observe_task_storage(std::addressof(work));

  const bool created = counts.allocated == 1 && counts.deallocated == 0;

  auto result =
      th::sync_wait(std::move(work) | ex::then([&](int value) noexcept {
                      return counts.deallocated == 1 ? value : -1;
                    }));

  return created && result && std::get<0>(*result) == 42 &&
         counts.deallocated == 1;
}

} // namespace

bool coroutine_scenario(unsigned index) {
  switch (index) {
  case 0:
    return ex::dependent_sender<stopped_awaitable>;
  case 1:
    return connect_awaitables();
  case 2:
    return connect_explicit_awaiters();
  case 3:
    return tasks();
  case 4:
    return task_scheduler();
  case 5:
    return task_scheduler_bulk();
  case 6:
    return forwarded_stop();
  case 7:
    return custom_stop();
  case 8:
    return await_completion_adaptation();
  case 9:
    return coroutine_frame_allocation();
  case 10:
    return coroutine_frame_allocation_failure();
  case 11:
    return coroutine_argument_unwind();
  default:
    return false;
  }
}
