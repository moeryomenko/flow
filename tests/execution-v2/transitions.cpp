#include <sched-flow/v2/execution.hpp>

#include <concepts>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {

namespace ex = sched_flow::v2::execution;
using loop_scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());

enum class error_reason { rejected };

struct outcome {
  std::thread::id agent;
  int value = 0;
  bool stopped = false;
  bool rejected = false;
};

struct environment {
  loop_scheduler current;
  loop_scheduler start;
  std::stop_token token;

  constexpr loop_scheduler query(ex::get_scheduler_t) const noexcept {
    return current;
  }

  constexpr loop_scheduler query(ex::get_start_scheduler_t) const noexcept {
    return start;
  }

  std::stop_token query(ex::get_stop_token_t) const noexcept { return token; }
};

struct receiver {
  using receiver_concept = ex::receiver_tag;

  environment env;
  ex::run_loop *origin;
  ex::run_loop *target;
  outcome *result;

  environment get_env() const noexcept { return env; }

  void finish() noexcept {
    result->agent = std::this_thread::get_id();
    origin->finish();
    target->finish();
  }

  void set_value(int value) && noexcept {
    result->value = value;
    finish();
  }

  void set_error(error_reason error) && noexcept {
    result->rejected = error == error_reason::rejected;
    finish();
  }

  void set_stopped() && noexcept {
    result->stopped = true;
    finish();
  }

  void set_error(std::exception_ptr) && noexcept { finish(); }
};

struct observe_schedulers : ex::forwarding_query_t {
  template <class E>
    requires requires(const E &env) {
      ex::get_start_scheduler(env);
      ex::get_scheduler(env);
    }
  auto operator()(const E &env) const noexcept {
    return std::pair{ex::get_start_scheduler(env), ex::get_scheduler(env)};
  }
};

template <class Sch, class S>
concept binary_schedule_from =
    requires(Sch sch, S source) { ex::schedule_from(sch, source); };

using just_type = decltype(ex::just(42));
static_assert(!binary_schedule_from<loop_scheduler, just_type>);
static_assert(ex::sender_in<decltype(ex::schedule_from(ex::just(42)))>);
static_assert(
    !ex::sender_in<decltype(ex::on(ex::inline_scheduler{}, ex::just(42))),
                   ex::env<>>);
static_assert(
    !ex::sender_in<decltype(ex::on(ex::just(42), ex::inline_scheduler{},
                                   ex::then([](int v) noexcept { return v; }))),
                   ex::env<>>);

template <class S, class E>
concept has_stopped_scheduler = requires(const S &source, const E &env) {
  ex::get_completion_scheduler<ex::set_stopped_t>(ex::get_env(source), env);
};

using transfer =
    decltype(ex::continues_on(ex::just(42), std::declval<loop_scheduler>()));
using stop_environment =
    decltype(ex::prop{ex::get_stop_token, std::stop_token{}});
static_assert(has_stopped_scheduler<transfer, stop_environment>);
static_assert(!has_stopped_scheduler<transfer, ex::env<>>);
static_assert(std::same_as<decltype(ex::get_completion_domain<ex::set_value_t>(
                               ex::get_env(std::declval<const transfer &>()),
                               std::declval<const stop_environment &>())),
                           ex::default_domain>);

class reject_scheduler {
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    R receiver;
    void start() & noexcept {
      ex::set_error(std::move(receiver), error_reason::rejected);
    }
  };

  struct leaf {
    using sender_concept = ex::sender_tag;

    auto get_env() const noexcept -> reject_scheduler;

    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      return ex::completion_signatures<ex::set_value_t(),
                                       ex::set_error_t(error_reason)>{};
    }
    template <class R> auto connect(R receiver) const noexcept {
      return operation<R>{std::move(receiver)};
    }
  };

public:
  using scheduler_concept = ex::scheduler_tag;
  auto schedule() const noexcept { return leaf{}; }
  bool operator==(const reject_scheduler &) const noexcept = default;

  constexpr ex::forward_progress_guarantee
  query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }

  reject_scheduler
  query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return {};
  }

  reject_scheduler
  query(ex::get_completion_scheduler_t<ex::set_error_t>) const noexcept {
    return {};
  }
};

auto reject_scheduler::leaf::get_env() const noexcept -> reject_scheduler {
  return {};
}

bool start_then_restore(bool current_is_target) {
  ex::run_loop origin;

  ex::run_loop target;

  auto origin_scheduler = origin.get_scheduler();

  auto target_scheduler = target.get_scheduler();
  auto current_scheduler =
      current_is_target ? target_scheduler : origin_scheduler;

  std::thread::id child_agent;

  bool observed = false;

  outcome result;

  auto source = ex::read_env(observe_schedulers{}) |
                ex::then([&](auto schedulers) noexcept {
                  child_agent = std::this_thread::get_id();
                  observed = schedulers.first == target_scheduler &&
                             schedulers.second == current_scheduler;

                  return 42;
                });
  auto op = ex::connect(ex::on(target_scheduler, std::move(source)),
                        receiver{{current_scheduler, origin_scheduler, {}},
                                 &origin,
                                 &target,
                                 &result});
  std::thread driver([&] { target.run(); });
  const auto driver_id = driver.get_id();

  ex::start(op);

  origin.run();

  driver.join();

  return observed && child_agent == driver_id && result.value == 42 &&
         result.agent == std::this_thread::get_id();
}

bool restore_child_completion() {
  ex::run_loop origin;

  ex::run_loop target;

  auto origin_scheduler = origin.get_scheduler();

  auto target_scheduler = target.get_scheduler();

  std::thread::id child_agent;

  std::thread::id adaptor_agent;

  outcome result;

  auto source = ex::just(20) | ex::continues_on(origin_scheduler) |
                ex::then([&](int value) noexcept {
                  child_agent = std::this_thread::get_id();
                  return value + 1;
                });
  auto work = std::move(source) |
              ex::on(target_scheduler, ex::then([&](int value) noexcept {
                       adaptor_agent = std::this_thread::get_id();
                       return value * 2;
                     }));
  auto op = ex::connect(
      std::move(work),
      receiver{
          {target_scheduler, origin_scheduler, {}}, &origin, &target, &result});
  std::thread driver([&] { target.run(); });
  const auto driver_id = driver.get_id();

  ex::start(op);

  origin.run();

  driver.join();

  return result.value == 42 && child_agent == std::this_thread::get_id() &&
         adaptor_agent == driver_id && result.agent == child_agent;
}

bool rejection_and_delayed_stop() {
  {
    ex::run_loop origin;

    ex::run_loop unused;

    outcome result;

    bool started = false;
    auto source = ex::just() | ex::then([&] noexcept {
                    started = true;
                    return 42;
                  });
    auto op = ex::connect(
        ex::starts_on(reject_scheduler{}, std::move(source)),
        receiver{{origin.get_scheduler(), origin.get_scheduler(), {}},
                 &origin,
                 &unused,
                 &result});
    ex::start(op);

    origin.run();

    unused.run();

    if (started || !result.rejected ||
        result.agent != std::this_thread::get_id()) {
      return false;
    }
  }

  ex::run_loop origin;

  ex::run_loop target;

  std::stop_source stop;

  outcome result;
  auto op = ex::connect(ex::continues_on(ex::just(42), target.get_scheduler()),
                        receiver{{origin.get_scheduler(),
                                  origin.get_scheduler(), stop.get_token()},
                                 &origin,
                                 &target,
                                 &result});
  ex::start(op);

  if (result.agent != std::thread::id{}) {
    return false;
  }

  stop.request_stop();

  std::thread driver([&] { target.run(); });
  const auto driver_id = driver.get_id();

  origin.run();

  driver.join();

  return result.stopped && result.value == 0 && result.agent == driver_id;
}

bool stopped_continuation_context() {
  ex::run_loop origin;

  ex::run_loop target;
  const auto target_scheduler = target.get_scheduler();

  std::stop_source stop;
  stop.request_stop();

  outcome result;

  auto work = ex::continues_on(ex::just(-1), target_scheduler) |
              ex::let_stopped([&]() noexcept {
                return ex::read_env(ex::get_start_scheduler) |
                       ex::then([&](auto scheduler) noexcept {
                         return scheduler == target_scheduler ? 42 : -2;
                       });
              });
  auto op = ex::connect(std::move(work),
                        receiver{{origin.get_scheduler(),
                                  origin.get_scheduler(), stop.get_token()},
                                 &origin,
                                 &target,
                                 &result});
  std::thread driver([&] { target.run(); });
  const auto driver_id = driver.get_id();

  ex::start(op);

  origin.run();

  driver.join();

  return result.value == 42 && result.agent == driver_id;
}

} // namespace

int main() {
  return start_then_restore(false) && start_then_restore(true) &&
                 restore_child_completion() && rejection_and_delayed_stop() &&
                 stopped_continuation_context()
             ? 0
             : 1;
}
