#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include <concepts>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {

namespace ex = flow::execution;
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

template <class Query, class S, class... E>
concept has_completion_query = requires(const S &source, E &&...env) {
  Query{}(ex::get_env(source), std::forward<E>(env)...);
};

struct ref_stopped_sender {
  using sender_concept = ex::sender_tag;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>)
      return ex::completion_signatures<ex::set_value_t()>{};
    else
      return ex::completion_signatures<ex::set_stopped_t()>{};
  }

  template <class R> auto connect(R receiver) const & {
    return ex::connect(ex::just(), std::move(receiver));
  }
  template <class R> auto connect(R receiver) const && {
    return ex::connect(ex::just_stopped(), std::move(receiver));
  }
};

struct reverse_ref_stopped_sender {
  using sender_concept = ex::sender_tag;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>)
      return ex::completion_signatures<ex::set_stopped_t()>{};
    else
      return ex::completion_signatures<ex::set_value_t()>{};
  }

  template <class R> auto connect(R receiver) const & {
    return ex::connect(ex::just_stopped(), std::move(receiver));
  }
  template <class R> auto connect(R receiver) const && {
    return ex::connect(ex::just(), std::move(receiver));
  }
};

struct dependent_stopped_sender {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>)
      return ex::detail::dependent_signatures{};
    else
      return ex::completion_signatures<ex::set_stopped_t()>{};
  }
};

struct unavailable_stopped_sender {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::detail::unavailable_signatures{};
  }
};

struct value_loop_scheduler {
  using scheduler_concept = ex::scheduler_tag;
  loop_scheduler resource;
  struct leaf {
    using sender_concept = ex::sender_tag;
    loop_scheduler resource;
    value_loop_scheduler get_env() const noexcept;
    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      return ex::completion_signatures<ex::set_value_t()>{};
    }
    template <class R> auto connect(R receiver) const {
      return ex::connect(ex::schedule(resource) | ex::unstoppable,
                         std::move(receiver));
    }
  };
  leaf schedule() const noexcept { return {resource}; }
  bool operator==(const value_loop_scheduler &) const noexcept = default;
  ex::forward_progress_guarantee
  query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
  template <class... E>
  value_loop_scheduler query(ex::get_completion_scheduler_t<ex::set_value_t>,
                             const E &...) const noexcept {
    return *this;
  }
  template <class... E>
  ex::default_domain query(ex::get_completion_domain_t<ex::set_value_t>,
                           const E &...) const noexcept {
    return {};
  }
};

value_loop_scheduler value_loop_scheduler::leaf::get_env() const noexcept {
  return {resource};
}

struct ref_schedule_scheduler : value_loop_scheduler {
  using value_loop_scheduler::value_loop_scheduler;
  explicit ref_schedule_scheduler(loop_scheduler resource)
      : value_loop_scheduler{resource} {}
  leaf schedule() & noexcept { return {resource}; }
  auto schedule() && noexcept { return ex::schedule(resource); }
  bool operator==(const ref_schedule_scheduler &) const noexcept = default;
};

struct domain_only_scheduler : value_loop_scheduler {
  explicit domain_only_scheduler(loop_scheduler resource)
      : value_loop_scheduler{resource} {}
  using value_loop_scheduler::query;
  auto schedule() const noexcept { return ex::schedule(resource); }
  bool operator==(const domain_only_scheduler &) const noexcept = default;
  ex::default_domain query(ex::get_completion_domain_t<ex::set_stopped_t>,
                           const auto &) const noexcept {
    return {};
  }
};

using inline_environment = decltype(ex::env{
    ex::prop{ex::get_scheduler, std::declval<loop_scheduler>()},
    ex::prop{ex::get_domain, ex::default_domain{}}});
using ref_transfer =
    decltype(ex::continues_on(ref_stopped_sender{}, ex::inline_scheduler{}));
using value_transfer =
    decltype(ex::continues_on(ex::just(), ex::inline_scheduler{}));
using reverse_transfer = decltype(ex::continues_on(reverse_ref_stopped_sender{},
                                                   ex::inline_scheduler{}));
using captured_transfer =
    decltype(ex::continues_on(ex::just_stopped(), ex::inline_scheduler{}));
using dependent_transfer = decltype(ex::continues_on(dependent_stopped_sender{},
                                                     ex::inline_scheduler{}));
using unavailable_transfer = decltype(ex::continues_on(
    unavailable_stopped_sender{}, ex::inline_scheduler{}));
using captured_loop_transfer = decltype(ex::continues_on(
    ex::just_stopped(), std::declval<value_loop_scheduler>()));
using ref_schedule_transfer = decltype(ex::continues_on(
    ex::just_stopped(), std::declval<ref_schedule_scheduler>()));
using domain_only_transfer = decltype(ex::continues_on(
    ex::just(), std::declval<domain_only_scheduler>()));
using ref_stop_environment =
    decltype(ex::prop{ex::get_stop_token, std::stop_token{}});
using stopped_scheduler_query =
    ex::get_completion_scheduler_t<ex::set_stopped_t>;
using stopped_domain_query = ex::get_completion_domain_t<ex::set_stopped_t>;
static_assert(ex::scheduler<ref_schedule_scheduler>);
static_assert(!std::same_as<
              decltype(ex::schedule(std::declval<ref_schedule_scheduler &>())),
              ex::schedule_result_t<ref_schedule_scheduler>>);
static_assert(ex::sender_in<ref_schedule_transfer, ref_stop_environment>);
static_assert(
    has_completion_query<stopped_scheduler_query, ref_schedule_transfer,
                         ref_stop_environment>);
static_assert(has_completion_query<stopped_domain_query, ref_schedule_transfer,
                                   ref_stop_environment>);
static_assert(ex::sender_in<domain_only_transfer, ref_stop_environment>);
static_assert(ex::sends_stopped<domain_only_transfer, ref_stop_environment>);
static_assert(has_completion_query<stopped_domain_query, domain_only_transfer,
                                   ref_stop_environment>);
static_assert(
    !has_completion_query<stopped_scheduler_query, domain_only_transfer,
                          ref_stop_environment>);
static_assert(ex::sender_in<ref_transfer &, inline_environment>);
static_assert(ex::sender_in<ref_transfer &&, inline_environment>);
static_assert(std::same_as<ex::completion_signatures_of_t<ref_transfer &,
                                                          inline_environment>,
                           ex::completion_signatures<ex::set_value_t()>>);
static_assert(std::same_as<ex::completion_signatures_of_t<ref_transfer &&,
                                                          inline_environment>,
                           ex::completion_signatures<ex::set_stopped_t()>>);
static_assert(
    has_completion_query<ex::get_completion_scheduler_t<ex::set_value_t>,
                         value_transfer, inline_environment>);
static_assert(has_completion_query<ex::get_completion_domain_t<ex::set_value_t>,
                                   value_transfer, inline_environment>);
static_assert(has_completion_query<ex::get_completion_domain_t<void>,
                                   value_transfer, inline_environment>);
static_assert(
    std::same_as<decltype(ex::get_completion_domain<>(
                     ex::get_env(std::declval<const value_transfer &>()),
                     std::declval<inline_environment>())),
                 decltype(ex::get_completion_domain<ex::set_value_t>(
                     ex::get_env(std::declval<const value_transfer &>()),
                     std::declval<inline_environment>()))>);
static_assert(!has_completion_query<stopped_scheduler_query, ref_transfer,
                                    inline_environment>);
static_assert(!has_completion_query<stopped_domain_query, ref_transfer,
                                    inline_environment>);
static_assert(ex::sender_in<const ref_transfer &, inline_environment> &&
              ex::sender_in<const ref_transfer &&, inline_environment>);
static_assert(!ex::sends_stopped<const ref_transfer &, inline_environment> &&
              ex::sends_stopped<const ref_transfer &&, inline_environment>);
static_assert(ex::sender_in<reverse_transfer &, inline_environment> &&
              ex::sender_in<reverse_transfer &&, inline_environment> &&
              ex::sender_in<const reverse_transfer &, inline_environment> &&
              ex::sender_in<const reverse_transfer &&, inline_environment>);
static_assert(
    ex::sends_stopped<reverse_transfer &, inline_environment> &&
    !ex::sends_stopped<reverse_transfer &&, inline_environment> &&
    ex::sends_stopped<const reverse_transfer &, inline_environment> &&
    !ex::sends_stopped<const reverse_transfer &&, inline_environment>);
static_assert(!has_completion_query<stopped_scheduler_query, reverse_transfer,
                                    inline_environment>);
static_assert(!has_completion_query<stopped_domain_query, reverse_transfer,
                                    inline_environment>);
static_assert(!has_completion_query<stopped_scheduler_query, ref_transfer>);
static_assert(!has_completion_query<stopped_domain_query, ref_transfer>);
static_assert(!has_completion_query<stopped_scheduler_query, ref_transfer,
                                    inline_environment, inline_environment>);
static_assert(!has_completion_query<stopped_domain_query, ref_transfer,
                                    inline_environment, inline_environment>);
static_assert(ex::sender_in<captured_transfer &, inline_environment> &&
              ex::sender_in<captured_transfer &&, inline_environment> &&
              ex::sends_stopped<captured_transfer &, inline_environment> &&
              ex::sends_stopped<captured_transfer &&, inline_environment>);
static_assert(has_completion_query<stopped_scheduler_query, captured_transfer,
                                   inline_environment>);
static_assert(has_completion_query<stopped_domain_query, captured_transfer,
                                   inline_environment>);
static_assert(ex::sender_in<dependent_transfer &&, inline_environment>);
static_assert(!ex::sender_in<dependent_transfer &, inline_environment>);
static_assert(!has_completion_query<stopped_scheduler_query, dependent_transfer,
                                    inline_environment>);
static_assert(!has_completion_query<stopped_domain_query, dependent_transfer,
                                    inline_environment>);
static_assert(!ex::sender_in<unavailable_transfer, inline_environment>);
static_assert(!has_completion_query<stopped_scheduler_query,
                                    unavailable_transfer, inline_environment>);
static_assert(!has_completion_query<stopped_domain_query, unavailable_transfer,
                                    inline_environment>);
static_assert(has_completion_query<stopped_scheduler_query,
                                   captured_loop_transfer, ex::env<>>);
static_assert(has_completion_query<stopped_domain_query, captured_loop_transfer,
                                   ex::env<>>);

struct inline_result_receiver {
  using receiver_concept = ex::receiver_tag;
  int *count;
  bool *stopped;
  std::thread::id *agent;

  void set_value() && noexcept { finish(false); }
  void set_stopped() && noexcept { finish(true); }
  void set_error(std::exception_ptr) && noexcept { finish(false); }
  void finish(bool is_stopped) noexcept {
    ++*count;
    *stopped = is_stopped;
    *agent = std::this_thread::get_id();
  }
};

bool ref_stopped_delivery() {
  const auto caller = std::this_thread::get_id();

  int count = 0;

  bool stopped = true;

  std::thread::id agent;

  auto source = ex::continues_on(ref_stopped_sender{}, ex::inline_scheduler{});
  auto first =
      ex::connect(source, inline_result_receiver{&count, &stopped, &agent});
  ex::start(first);

  if (count != 1 || stopped || agent != caller)
    return false;

  count = 0;
  agent = {};
  auto second = ex::connect(std::move(source),
                            inline_result_receiver{&count, &stopped, &agent});
  ex::start(second);

  return count == 1 && stopped && agent == caller;
}

struct loop_stopped_receiver {
  using receiver_concept = ex::receiver_tag;
  ex::run_loop *loop;
  int *count;
  std::thread::id *agent;
  std::stop_token token{};
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_stopped() && noexcept {
    ++*count;
    *agent = std::this_thread::get_id();
    loop->finish();
  }
  void set_error(std::exception_ptr) && noexcept { loop->finish(); }
};

bool captured_stopped_delivery() {
  for (bool lvalue : {false, true}) {
    ex::run_loop loop;

    auto scheduler = value_loop_scheduler{loop.get_scheduler()};

    auto source = ex::continues_on(ex::just_stopped(), scheduler);
    if (ex::get_completion_scheduler<ex::set_stopped_t>(
            ex::get_env(source), ex::env<>{}) != scheduler)
      return false;

    int count = 0;

    std::thread::id agent;

    std::thread driver([&] { loop.run(); });
    const auto driver_id = driver.get_id();

    if (lvalue) {
      auto op =
          ex::connect(source, loop_stopped_receiver{&loop, &count, &agent});
      ex::start(op);

      driver.join();
    } else {
      auto op = ex::connect(std::move(source),
                            loop_stopped_receiver{&loop, &count, &agent});
      ex::start(op);

      driver.join();
    }

    if (count != 1 || agent != driver_id || agent == std::this_thread::get_id())
      return false;
  }

  return true;
}

bool stopped_loop_delivery() {
  ex::run_loop loop;
  auto scheduler = loop.get_scheduler();
  auto source = ex::continues_on(ex::just_stopped(), scheduler);

  std::stop_source stop;
  stop.request_stop();

  auto environment = ex::prop{ex::get_stop_token, stop.get_token()};
  if (ex::get_completion_scheduler<ex::set_stopped_t>(ex::get_env(source),
                                                      environment) != scheduler)
    return false;

  int count = 0;

  std::thread::id agent;
  auto op = ex::connect(
      std::move(source),
      loop_stopped_receiver{&loop, &count, &agent, stop.get_token()});
  std::thread driver([&] { loop.run(); });
  const auto driver_id = driver.get_id();

  ex::start(op);

  driver.join();

  return count == 1 && agent == driver_id &&
         agent != std::this_thread::get_id();
}

using transfer =
    decltype(ex::continues_on(ex::just(42), std::declval<loop_scheduler>()));
using stop_environment =
    decltype(ex::prop{ex::get_stop_token, std::stop_token{}});
using stopped_loop_transfer = decltype(ex::continues_on(
    ex::just_stopped(), std::declval<loop_scheduler>()));
static_assert(has_stopped_scheduler<transfer, stop_environment>);
static_assert(has_stopped_scheduler<stopped_loop_transfer, stop_environment>);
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
  using namespace boost::ut;

  "ref_stopped_delivery"_test = [] { expect(ref_stopped_delivery()); };

  "captured_stopped_delivery"_test = [] {
    expect(captured_stopped_delivery());
  };

  "stopped_loop_delivery"_test = [] { expect(stopped_loop_delivery()); };

  "start_then_restore_from_origin"_test = [] {
    expect(start_then_restore(false));
  };

  "start_then_restore_from_target"_test = [] {
    expect(start_then_restore(true));
  };

  "restore_child_completion"_test = [] { expect(restore_child_completion()); };

  "rejection_and_delayed_stop"_test = [] {
    expect(rejection_and_delayed_stop());
  };

  "stopped_continuation_context"_test = [] {
    expect(stopped_continuation_context());
  };

  return cfg<override>.run();
}
