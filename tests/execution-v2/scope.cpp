#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include <atomic>
#include <barrier>
#include <concepts>
#include <cstdlib>
#include <exception>
#include <memory>
#include <optional>
#include <stop_token>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {

namespace ex = flow::execution;
namespace th = flow::execution;

using simple_token = ex::simple_counting_scope::token;
using counted_token = ex::counting_scope::token;
static_assert(ex::scope_token<simple_token> && ex::scope_token<counted_token>);
static_assert(!ex::scope_token<int>);
static_assert(!ex::scope_association<int>);
static_assert(!std::move_constructible<ex::simple_counting_scope>);
static_assert(!std::move_constructible<ex::counting_scope>);

template <class S>
concept can_spawn = requires(S &&work, simple_token token) {
  { ex::spawn(std::forward<S>(work), token) } -> std::same_as<void>;
};

static_assert(can_spawn<decltype(ex::just())>);
static_assert(!can_spawn<decltype(ex::just(42))>);
static_assert(!can_spawn<decltype(ex::just_error(42))>);

template <class Sch, class Token = ex::never_stop_token> struct join_receiver {
  using receiver_concept = ex::receiver_tag;
  Sch scheduler;
  unsigned *outcome;
  Token token{};

  auto get_env() const noexcept {
    return ex::env{ex::prop{ex::get_start_scheduler, scheduler},
                   ex::prop{ex::get_stop_token, token}};
  }

  void set_value() && noexcept { *outcome = 1; }
  void set_stopped() && noexcept { *outcome = 2; }
};

bool queue_multiple_joiners() {
  ex::simple_counting_scope scope;
  auto token = scope.get_token();

  auto first = token.try_associate();

  auto last = first.try_associate();
  if (!first || !last) {
    return false;
  }

  ex::run_loop loop;

  unsigned values[2]{};

  auto operation_a = ex::connect(
      scope.join(), join_receiver{loop.get_scheduler(), &values[0]});
  auto operation_b = ex::connect(
      scope.join(), join_receiver{loop.get_scheduler(), &values[1]});

  ex::start(operation_a);
  ex::start(operation_b);

  first = {};

  scope.close();

  if (last.try_associate() || token.try_associate() || values[0] || values[1]) {
    return false;
  }

  last = {};

  if (values[0] || values[1]) {
    return false;
  }

  loop.finish();
  loop.run();

  return values[0] == 1 && values[1] == 1 &&
         th::sync_wait(scope.join()).has_value();
}

bool close_race() {
  ex::simple_counting_scope scope;
  auto token = scope.get_token();

  std::barrier start(2);

  std::atomic<bool> acquired = false;
  std::thread associator([&] {
    start.arrive_and_wait();

    const auto association = token.try_associate();
    acquired.store(bool(association), std::memory_order_relaxed);
  });
  start.arrive_and_wait();

  scope.close();

  associator.join();

  static_cast<void>(acquired.load(std::memory_order_relaxed));

  return !token.try_associate() && th::sync_wait(scope.join()).has_value();
}

bool associate_lifetime() {
  ex::simple_counting_scope scope;
  auto token = scope.get_token();
  auto source = ex::just() | ex::associate(token);

  scope.close();

  auto rejected_copy = source;
  const bool stopped = !th::sync_wait(std::move(rejected_copy));

  unsigned joined = 0;
  auto join =
      ex::connect(scope.join(), join_receiver{ex::inline_scheduler{}, &joined});
  ex::start(join);

  const bool waits_for_sender = joined == 0;

  const auto original = th::sync_wait(std::move(source));

  return stopped && waits_for_sender && original && joined == 1;
}

struct custom_association {
  using Lease = decltype(std::declval<simple_token>().try_associate());
  Lease lease;

  custom_association() { throw 38; }
  explicit custom_association(Lease &&existing) noexcept
      : lease(std::move(existing)) {}
  custom_association(custom_association &&) noexcept = default;
  custom_association &operator=(custom_association &&) noexcept = default;
  explicit operator bool() const noexcept { return bool(lease); }
  custom_association try_associate() const noexcept {
    return custom_association(lease.try_associate());
  }
};

struct custom_token {
  simple_token token;

  template <ex::sender S> S &&wrap(S &&source) const noexcept {
    return std::forward<S>(source);
  }
  custom_association try_associate() const noexcept {
    return custom_association(token.try_associate());
  }
};

static_assert(ex::scope_association<custom_association> &&
              ex::scope_token<custom_token>);

bool uses_owned_association() {
  ex::simple_counting_scope scope;
  auto work = ex::associate(ex::just(42), custom_token{scope.get_token()});
  auto moved = std::move(work);
  const auto result = th::sync_wait(std::move(moved));
  const auto joined = th::sync_wait(scope.join());

  return result && std::get<0>(*result) == 42 && joined;
}

bool spawn_results() {
  ex::simple_counting_scope scope;
  auto token = scope.get_token();

  unsigned calls = 0;
  ex::spawn(ex::just() | ex::then([&]() noexcept { ++calls; }), token);
  auto success = ex::spawn_future(ex::just(42), token);
  auto failure = ex::spawn_future(ex::just_error(19), token);

  scope.close();

  ex::spawn(ex::just() | ex::then([&]() noexcept { ++calls; }), token);

  unsigned joined = 0;
  auto join =
      ex::connect(scope.join(), join_receiver{ex::inline_scheduler{}, &joined});
  ex::start(join);

  const auto value = th::sync_wait(std::move(success));

  const bool retained = joined == 0;

  bool caught = false;

  try {
    static_cast<void>(th::sync_wait(
        std::move(failure) | ex::upon_error([](int v) -> int { throw v; })));
  } catch (int error) {
    caught = error == 19;
  }

  return calls == 1 && retained && value && std::get<0>(*value) == 42 &&
         caught && joined == 1;
}

bool discarded_future() {
  ex::counting_scope scope;

  ex::run_loop loop;

  auto token = scope.get_token();

  bool stopped = false;

  bool value = false;
  {
    auto future = ex::spawn_future(
        ex::schedule(loop.get_scheduler()) | ex::then([&]() noexcept {
          value = true;
        }) | ex::upon_stopped([&]() noexcept { stopped = true; }),
        token);
  }

  unsigned joined = 0;
  auto join =
      ex::connect(scope.join(), join_receiver{ex::inline_scheduler{}, &joined});
  ex::start(join);

  const auto waiting = joined == 0;

  loop.finish();
  loop.run();

  return waiting && stopped && !value && joined == 1;
}

bool stop_callbacks() {
  ex::counting_scope scope;

  ex::run_loop loop;

  auto token = scope.get_token();

  bool child_stopped = false;
  auto future = ex::spawn_future(
      ex::schedule(loop.get_scheduler()) |
          ex::upon_stopped([&]() noexcept { child_stopped = true; }),
      token);

  std::stop_source external;

  unsigned result = 0;
  auto future_op = ex::connect(
      std::move(future),
      join_receiver{ex::inline_scheduler{}, &result, external.get_token()});
  ex::start(future_op);

  external.request_stop();

  const bool observer_stopped = result == 2;

  scope.request_stop();

  unsigned joined = 0;
  auto join =
      ex::connect(scope.join(), join_receiver{ex::inline_scheduler{}, &joined});
  ex::start(join);

  const bool joining = joined == 0;

  loop.finish();
  loop.run();

  return observer_stopped && joining && child_stopped && result == 2 &&
         joined == 1;
}

template <class R> class stop_operation {
  struct notify {
    stop_operation *operation;
    void operator()() const noexcept {
      auto *state = operation;
      state->callback_.reset();
      ex::set_stopped(std::move(state->receiver_));
    }
  };

  using Callback =
      ex::stop_callback_for_t<ex::stop_token_of_t<ex::env_of_t<R>>, notify>;

public:
  using operation_state_concept = ex::operation_state_tag;
  explicit stop_operation(R receiver) noexcept
      : receiver_(std::move(receiver)) {}
  stop_operation(stop_operation &&) = delete;

  void start() & noexcept {
    callback_.emplace(ex::get_stop_token(ex::get_env(receiver_)), notify{this});
  }

private:
  R receiver_;
  std::optional<Callback> callback_;
};

struct stop_sender {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_stopped_t()>{};
  }
  template <class R> auto connect(R receiver) const noexcept {
    return stop_operation<R>(std::move(receiver));
  }
};

struct retiring_receiver {
  using receiver_concept = ex::receiver_tag;
  std::stop_token token;
  unsigned *calls;
  void *owner;
  void (*retire)(void *) noexcept;

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_stopped() && noexcept {
    ++*calls;
    retire(owner);
  }
};

bool reentrant_stop(bool from_scope) {
  ex::counting_scope scope;

  std::stop_source external;

  auto future = ex::spawn_future(stop_sender{}, scope.get_token());

  unsigned calls = 0;

  using Owner = std::unique_ptr<
      ex::connect_result_t<decltype(future), retiring_receiver>>;

  Owner owner;
  owner =
      std::make_unique<Owner::element_type>(ex::detail::emplace_operation{[&] {
        return ex::connect(
            std::move(future),
            retiring_receiver{external.get_token(), &calls, &owner,
                              [](void *storage) noexcept {
                                static_cast<Owner *>(storage)->reset();
                              }});
      }});
  ex::start(*owner);

  unsigned joined = 0;
  auto joining =
      ex::connect(scope.join(), join_receiver{ex::inline_scheduler{}, &joined});
  ex::start(joining);

  if (from_scope) {
    scope.request_stop();
  } else {
    external.request_stop();
  }

  return !owner && calls == 1 && joined == 1;
}

using allocator_environment =
    ex::prop<ex::get_allocator_t, std::allocator<int>>;

struct allocator_sender {
  using sender_concept = ex::sender_tag;
  unsigned *calls;

  auto get_env() const noexcept {
    return allocator_environment{ex::get_allocator, std::allocator<int>{}};
  }

  template <class Self, class E>
    requires std::invocable<ex::get_allocator_t, E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t()>{};
  }

  template <class R> auto connect(R receiver) const {
    static_cast<void>(ex::get_allocator(ex::get_env(receiver)));

    return ex::connect(ex::just() |
                           ex::then([calls = calls] noexcept { ++*calls; }),
                       std::move(receiver));
  }
};

static_assert(ex::sender_in<allocator_sender, allocator_environment>);
static_assert(!ex::sender_in<allocator_sender, ex::env<>>);
static_assert(std::invocable<ex::spawn_t, allocator_sender, simple_token>);
static_assert(
    std::invocable<ex::spawn_future_t, allocator_sender, simple_token>);

struct future_query : ex::forwarding_query_t {
  template <class E>
    requires requires(const E &environment, future_query query) {
      environment.query(query);
    }
  int operator()(const E &environment) const noexcept {
    return environment.query(*this);
  }
};

bool dependent_future() {
  auto child = ex::read_env(future_query{});

  static_assert(!ex::sender_in<decltype(child)>);

  static_assert(!ex::sender_in<decltype(child), ex::env<>>);

  ex::simple_counting_scope scope;
  auto future = ex::spawn_future(std::move(child), scope.get_token(),
                                 ex::prop{future_query{}, 42});
  auto result = th::sync_wait(std::move(future));
  auto joined = th::sync_wait(scope.join());

  return result && std::get<0>(*result) == 42 && joined;
}

bool allocator_selection() {
  ex::simple_counting_scope scope;

  unsigned calls = 0;

  auto token = scope.get_token();
  ex::spawn(allocator_sender{&calls}, token);
  auto from_sender = ex::spawn_future(allocator_sender{&calls}, token);
  auto from_caller = ex::spawn_future(
      allocator_sender{&calls}, token,
      allocator_environment{ex::get_allocator, std::allocator<int>{}});

  const auto sender_value = th::sync_wait(std::move(from_sender));
  const auto caller_value = th::sync_wait(std::move(from_caller));
  const auto joined = th::sync_wait(scope.join());

  return sender_value && caller_value && joined && calls == 3;
}

void destroy_unjoined_scope() {
  ex::simple_counting_scope scope;
  auto association = scope.get_token().try_associate();
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "unjoined") {
    std::set_terminate([] { std::_Exit(EXIT_SUCCESS); });
    destroy_unjoined_scope();

    return EXIT_FAILURE;
  }
  using namespace boost::ut;

  "queue_multiple_joiners"_test = [] { expect(queue_multiple_joiners()); };

  "close_race"_test = [] { expect(close_race()); };

  "associate_lifetime"_test = [] { expect(associate_lifetime()); };

  "uses_owned_association"_test = [] { expect(uses_owned_association()); };

  "spawn_results"_test = [] { expect(spawn_results()); };

  "discarded_future"_test = [] { expect(discarded_future()); };

  "stop_callbacks"_test = [] { expect(stop_callbacks()); };

  "reentrant_stop_scope"_test = [] { expect(reentrant_stop(true)); };

  "reentrant_stop_external"_test = [] { expect(reentrant_stop(false)); };

  "dependent_future"_test = [] { expect(dependent_future()); };

  "allocator_selection"_test = [] { expect(allocator_selection()); };
  return cfg<override>.run();
}
