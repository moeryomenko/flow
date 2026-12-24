#include "consumer/signature-fixtures.hpp"
#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include <array>
#include <atomic>
#include <exception>
#include <latch>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace {

namespace ex = flow::execution;
namespace self = flow::execution;

template <class R> class stop_operation {
  struct notification {
    stop_operation *operation;
    void operator()() const noexcept {
      auto *arrived = operation->arrived_;
      auto *leave = operation->leave_;
      operation->complete();
      if (arrived != nullptr) {
        arrived->count_down();

        const std::lock_guard wait_for_observer(*leave);
      }
    }
  };
  using Callback = ex::inplace_stop_callback<notification>;

public:
  using operation_state_concept = ex::operation_state_tag;

  explicit stop_operation(R receiver, std::latch *arrived,
                          std::mutex *leave) noexcept
      : receiver_(std::move(receiver)), arrived_(arrived), leave_(leave) {}
  stop_operation(stop_operation &&) = delete;

  void start() & noexcept {
    const auto token = ex::get_stop_token(ex::get_env(receiver_));

    if (token.stop_requested()) {
      complete();
    } else {
      callback_.emplace(token, notification{this});
    }
  }

private:
  void complete() noexcept {
    callback_.reset();
    ex::set_stopped(std::move(receiver_));
  }

  R receiver_;
  std::latch *arrived_;
  std::mutex *leave_;
  std::optional<Callback> callback_;
};

struct stop_sender {
  using sender_concept = ex::sender_tag;
  std::latch *arrived = nullptr;
  std::mutex *leave = nullptr;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_stopped_t()>{};
  }

  template <class R> auto connect(R receiver) const noexcept {
    return stop_operation<R>{std::move(receiver), arrived, leave};
  }
};

struct completions {
  int value = 0;
  int error = 0;
  unsigned count = 0;
  bool stopped = false;
};

template <class Token> struct observer {
  using receiver_concept = ex::receiver_tag;

  Token token;
  void *owner;
  void (*destroy)(void *) noexcept;
  completions *result;

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }

  void set_value() && noexcept { retire({.value = 42}); }
  void set_value(int value) && noexcept { retire({.value = value}); }
  void set_error(int error) && noexcept { retire({.error = error}); }
  void set_stopped() && noexcept { retire({.stopped = true}); }

private:
  void retire(completions completion) noexcept {
    auto *output = result;
    completion.count = output->count + 1;
    destroy(owner);
    *output = completion;
  }
};

template <class Source, class Stop>
auto connect_destroying(Source &&source, Stop &stop, completions &result,
                        auto &owner) {
  using Token = decltype(stop.get_token());

  using Owner = std::remove_reference_t<decltype(owner)>;

  using State = typename Owner::element_type;

  auto destroy = [](void *storage) noexcept {
    static_cast<Owner *>(storage)->reset();
  };

  owner = std::make_unique<State>(ex::detail::emplace_operation{[&] {
    return ex::connect(
        std::forward<Source>(source),
        observer<Token>{stop.get_token(), &owner, destroy, &result});
  }});
}

template <class Stop> bool stop_reenters_parent() {
  Stop stop;

  auto work = ex::when_all(stop_sender{}, stop_sender{});

  using Receiver = observer<decltype(stop.get_token())>;

  std::unique_ptr<ex::connect_result_t<decltype(work), Receiver>> owner;

  completions result;

  connect_destroying(std::move(work), stop, result, owner);

  ex::start(*owner);
  if (!owner || result.count != 0) {
    return false;
  }

  stop.request_stop();

  return !owner && result.count == 1 && result.stopped;
}

bool pre_stop_and_error_wins() {
  std::stop_source stop;
  stop.request_stop();

  auto work = ex::when_all(stop_sender{}, ex::just_error(73));

  using Receiver = observer<std::stop_token>;

  std::unique_ptr<ex::connect_result_t<decltype(work), Receiver>> owner;

  completions result;

  connect_destroying(std::move(work), stop, result, owner);

  ex::start(*owner);
  if (owner || result.error != 73 || result.count != 1 || result.stopped) {
    return false;
  }

  static_assert(!std::invocable<decltype(ex::when_all)>);

  static_assert(!std::invocable<decltype(ex::when_all_with_variant)>);

  auto empty = ex::just();

  std::unique_ptr<ex::connect_result_t<decltype(empty), Receiver>> empty_owner;

  completions empty_result;
  connect_destroying(std::move(empty), stop, empty_result, empty_owner);
  ex::start(*empty_owner);

  return !empty_owner && empty_result.count == 1 && empty_result.value == 42;
}

bool late_stop() {
  std::stop_source stop;

  auto work = ex::when_all(ex::just(42));

  std::unique_ptr<
      ex::connect_result_t<decltype(work), observer<std::stop_token>>>
      owner;

  completions result;
  connect_destroying(std::move(work), stop, result, owner);
  ex::start(*owner);

  stop.request_stop();

  return !owner && result.count == 1 && result.value == 42;
}

bool callback_retirement() {
  std::stop_source stop;

  std::latch arrived(1);

  std::mutex leave;
  std::unique_lock gate(leave);
  auto work = ex::when_all(stop_sender{&arrived, &leave});

  std::unique_ptr<
      ex::connect_result_t<decltype(work), observer<std::stop_token>>>
      owner;

  completions result;
  connect_destroying(std::move(work), stop, result, owner);
  ex::start(*owner);

  std::thread requester([&] { stop.request_stop(); });

  arrived.wait();

  const bool pending = owner != nullptr && result.count == 0;

  gate.unlock();

  requester.join();

  return pending && !owner && result.count == 1 && result.stopped;
}

struct payload {
  payload() = default;
  payload(payload &&) noexcept = default;
  payload(const payload &) { throw 37; }
};

bool storage_failure() {
  const payload value;
  auto throwing = ex::just() |
                  ex::then([&]() noexcept -> const payload & { return value; });
  auto work = ex::when_all(std::move(throwing), ex::just(42));

  try {
    static_cast<void>(self::sync_wait(std::move(work)));

    return false;
  } catch (int error) {
    return error == 37;
  }
}

bool published_in_input_order() {
  ex::run_loop first;

  ex::run_loop second;

  std::latch ready(2);

  std::array<std::thread::id, 2> agents;
  auto scheduled = [&](ex::run_loop &loop, int index, int value) {
    return ex::schedule(loop.get_scheduler()) |
           ex::then([&, index, value] noexcept {
             agents[index] = std::this_thread::get_id();

             ready.arrive_and_wait();

             return value;
           });
  };
  auto work = ex::when_all(scheduled(first, 0, 20), scheduled(second, 1, 22));
  first.finish();

  second.finish();

  // A pre-finished driver can retire immediately unless work is queued first.
  struct target {
    using receiver_concept = ex::receiver_tag;
    std::array<int, 2> *values;
    void set_value(int a, int b) && noexcept { *values = {a, b}; }
    void set_stopped() && noexcept {}
  };

  std::array<int, 2> result{};
  auto operation = ex::connect(std::move(work), target{&result});
  ex::start(operation);

  std::thread a([&] { first.run(); });

  std::thread b([&] { second.run(); });

  const auto one = a.get_id();

  const auto two = b.get_id();

  a.join();

  b.join();

  return result == std::array{20, 22} && agents == std::array{one, two};
}

bool both_waits() {
  auto plain = self::sync_wait(ex::when_all(ex::just(20), ex::just(22)));

  auto varied = self::sync_wait_with_variant(
      ex::when_all_with_variant(ex::just(20), ex::just(22)));
  if (!plain || *plain != std::tuple{20, 22} || !varied) {
    return false;
  }

  const auto &[first, second] = std::get<0>(*varied);

  return std::get<0>(first) == std::tuple{20} &&
         std::get<0>(second) == std::tuple{22};
}

bool racing_errors() {
  ex::run_loop first;

  ex::run_loop second;

  std::latch ready(2);
  auto failure = [&](ex::run_loop &loop, int error) {
    return ex::schedule(loop.get_scheduler()) |
           ex::let_value([&, error] noexcept {
             ready.arrive_and_wait();

             return ex::just_error(error);
           });
  };

  completions result;

  auto work = ex::when_all(failure(first, 17), failure(second, 29));
  auto operation = ex::connect(
      std::move(work),
      observer<std::stop_token>{{}, nullptr, [](void *) noexcept {}, &result});
  ex::start(operation);

  first.finish();

  second.finish();

  std::thread a([&] { first.run(); });

  std::thread b([&] { second.run(); });

  a.join();

  b.join();

  return result.count == 1 && (result.error == 17 || result.error == 29);
}

} // namespace

int main() {
  using namespace boost::ut;

  "standard_stop_reenters_parent"_test = [] {
    expect(stop_reenters_parent<std::stop_source>());
  };

  "inplace_stop_reenters_parent"_test = [] {
    expect(stop_reenters_parent<ex::inplace_stop_source>());
  };

  "pre_stop_and_error_wins"_test = [] { expect(pre_stop_and_error_wins()); };

  "late_stop"_test = [] { expect(late_stop()); };

  "callback_retirement"_test = [] { expect(callback_retirement()); };

  "storage_failure"_test = [] { expect(storage_failure()); };

  "published_in_input_order"_test = [] { expect(published_in_input_order()); };

  "racing_errors"_test = [] { expect(racing_errors()); };

  "both_waits"_test = [] { expect(both_waits()); };
  return cfg<override>.run();
}

namespace signature_test {

template <class A, class B> using fan = decltype(ex::when_all(A{}, B{}));

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
// Ordered child validation per [exec.when.all]/9.
static_assert(ex::dependent_sender<fan<dep, bad>>,
              "first dependency must survive");
static_assert(!ex::dependent_sender<fan<bad, dep>>,
              "first unavailable must survive");
static_assert(!ex::dependent_sender<fan<multi, dep>>,
              "first invalid fan child must survive");
static_assert(ex::dependent_sender<fan<dep, multi>>,
              "first dependency precedes invalid fan child");
#else
static_assert(!ex::dependent_sender<fan<dep, bad>>);
static_assert(ex::dependent_sender<fan<multi, dep>>);
#endif
static_assert(unusable<fan<dep, bad>, E> && unusable<fan<bad, dep>, E>);
static_assert(unusable<fan<multi, dep>, E> && unusable<fan<dep, multi>, E>);

struct immovable {
  immovable(const immovable &) = delete;
};

using uncapturable = leaf<ex::set_value_t(immovable &)>;

template <class A, class B> consteval bool check_pair() {
  constexpr bool first_dep = std::same_as<A, dep>;
  constexpr bool second_dep = std::same_as<B, dep>;
  constexpr bool valid_a = std::same_as<A, good> || first_dep;
  constexpr bool valid_b = std::same_as<B, good> || second_dep;

  using F = fan<A, B>;

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
  static_assert(ex::dependent_sender<F> ==
                (first_dep || (valid_a && second_dep)));

#else
  constexpr bool typed_dependency = (first_dep || second_dep) &&
                                    !std::same_as<A, bad> &&
                                    !std::same_as<B, bad>;

  static_assert(ex::dependent_sender<F> == typed_dependency);
#endif
  static_assert(ex::sender_in<F, E> == (valid_a && valid_b));

  static_assert(ex::sender_in<F> ==
                (valid_a && valid_b && !first_dep && !second_dep));

  using Variant = decltype(ex::when_all_with_variant(A{}, B{}));

#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
  static_assert(ex::dependent_sender<Variant> ==
                (first_dep || (!std::same_as<A, bad> && second_dep)));

#else
  static_assert(ex::dependent_sender<Variant> == typed_dependency);
#endif
  static_assert(ex::sender_in<Variant, E> ==
                (!std::same_as<A, bad> && !std::same_as<B, bad>));

  return true;
}

template <class... S> consteval bool pairs() {
  return (check_pair<S, good>() && ...) && (check_pair<S, dep>() && ...) &&
         (check_pair<S, multi>() && ...) && (check_pair<S, bad>() && ...);
}
static_assert(pairs<good, dep, multi, bad>());
#if defined(SCHED_FLOW_EXECUTION_CXX26_PACKS)
static_assert(!ex::dependent_sender<fan<uncapturable, dep>>);
static_assert(ex::dependent_sender<fan<dep, uncapturable>>);
static_assert(!ex::dependent_sender<fan<multi, foreign_throw>>);
static_assert(ex::dependent_sender<fan<dep, foreign_throw>>);
#else
static_assert(ex::dependent_sender<fan<uncapturable, dep>>);
#endif
} // namespace signature_test
