#include <sched-flow/execution/hosted.hpp>

#ifdef TEST_NATIVE_CPU_GATE
#include "native-gates.hpp"
#endif

#include <atomic>
#include <chrono>
#include <concepts>
#include <exception>
#include <memory>
#include <semaphore>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {

namespace sf = sched_flow;
namespace ex = flow::execution;
using namespace std::chrono_literals;

template <class Tag, class Q, class... E>
concept has_completion_scheduler = requires(Q &&attributes, E &&...env) {
  ex::get_completion_scheduler<Tag>(std::forward<Q>(attributes),
                                    std::forward<E>(env)...);
};

template <class Tag, class Q, class... E>
concept has_completion_domain = requires(Q &&attributes, E &&...env) {
  ex::get_completion_domain<Tag>(std::forward<Q>(attributes),
                                 std::forward<E>(env)...);
};

template <class Tag, bool Scheduler, bool Domain, class S, class... E>
consteval bool pair_availability() {
  using A = ex::env_of_t<ex::schedule_result_t<S>>;

  return has_completion_scheduler<Tag, S, E...> == Scheduler &&
         has_completion_scheduler<Tag, S &, E...> == Scheduler &&
         has_completion_scheduler<Tag, const S &, E...> == Scheduler &&
         has_completion_scheduler<Tag, A, E...> == Scheduler &&
         has_completion_scheduler<Tag, A &, E...> == Scheduler &&
         has_completion_scheduler<Tag, const A &, E...> == Scheduler &&
         has_completion_domain<Tag, S, E...> == Domain &&
         has_completion_domain<Tag, S &, E...> == Domain &&
         has_completion_domain<Tag, const S &, E...> == Domain &&
         has_completion_domain<Tag, A, E...> == Domain &&
         has_completion_domain<Tag, A &, E...> == Domain &&
         has_completion_domain<Tag, const A &, E...> == Domain;
}

template <class S, class... E>
constexpr bool value_only =
    pair_availability<ex::set_value_t, true, sizeof...(E) != 0, S, E...>() &&
    pair_availability<ex::set_error_t, false, false, S, E...>() &&
    pair_availability<ex::set_stopped_t, false, false, S, E...>() &&
    pair_availability<void, false, sizeof...(E) != 0, S, E...>();

template <class Tag, class S, class... E>
bool coherent_queries(const S &scheduler, const E &...environment) {
  auto sender = ex::schedule(scheduler);
  const auto attrs = ex::get_env(sender);

  using A = decltype(attrs);

  static_assert(has_completion_scheduler<Tag, S, E...> ==
                has_completion_scheduler<Tag, A, E...>);

  static_assert(has_completion_domain<Tag, S, E...> ==
                has_completion_domain<Tag, A, E...>);
  if constexpr (has_completion_domain<Tag, S, E...>) {
    static_assert(
        std::same_as<
            decltype(ex::get_completion_domain<Tag>(scheduler, environment...)),
            decltype(ex::get_completion_domain<Tag>(attrs, environment...))>);

    static_assert(
        noexcept(ex::get_completion_domain<Tag>(attrs, environment...)));
  }
  if constexpr (has_completion_scheduler<Tag, S, E...>) {
    static_assert(std::same_as<decltype(ex::get_completion_scheduler<Tag>(
                                   scheduler, environment...)),
                               decltype(ex::get_completion_scheduler<Tag>(
                                   attrs, environment...))>);

    static_assert(
        noexcept(ex::get_completion_scheduler<Tag>(attrs, environment...)));

    return ex::get_completion_scheduler<Tag>(scheduler, environment...) ==
           ex::get_completion_scheduler<Tag>(attrs, environment...);
  }

  return true;
}

template <class S, class... E>
bool coherent_tags(const S &scheduler, const E &...environment) {
  return coherent_queries<ex::set_value_t>(scheduler, environment...) &&
         coherent_queries<ex::set_error_t>(scheduler, environment...) &&
         coherent_queries<ex::set_stopped_t>(scheduler, environment...) &&
         coherent_queries<void>(scheduler, environment...);
}

template <class S>
concept has_scheduler_adapter =
    requires(const S &scheduler) { ex::as_scheduler(scheduler); };

using native_loop_scheduler =
    decltype(std::declval<sf::native_detail::run_loop &>().get_scheduler());
using loop_scheduler =
    decltype(ex::as_scheduler(std::declval<native_loop_scheduler>()));
using native_loop_sender = ex::schedule_result_t<loop_scheduler>;
using task_sender =
    decltype(ex::enqueue(std::declval<sf::cpu::task_scheduler>()));
using vector_sender =
    decltype(ex::enqueue(std::declval<sf::cpu::vector_scheduler>()));

struct invalid_token_env {
  int query(ex::get_stop_token_t) const noexcept;
};

using named_loop_scheduler =
    decltype(std::declval<ex::run_loop &>().get_scheduler());
using named_loop_source = ex::schedule_result_t<named_loop_scheduler>;
using manual_scheduler =
    decltype(std::declval<ex::manual_execution_context &>().get_scheduler());
using stop_env = ex::prop<ex::get_stop_token_t, std::stop_token>;
using inplace_env = ex::prop<ex::get_stop_token_t, ex::inplace_stop_token>;
using never_env = ex::prop<ex::get_stop_token_t, ex::never_stop_token>;

static_assert(ex::sender_in<named_loop_source, ex::env<>>);
static_assert(!ex::sends_stopped<named_loop_source, ex::env<>>);
static_assert(ex::sender_in<named_loop_source, stop_env>);
static_assert(ex::sends_stopped<named_loop_source, stop_env>);
static_assert(!ex::sender_in<named_loop_source, invalid_token_env>);
static_assert(
    pair_availability<ex::set_stopped_t, true, false, named_loop_scheduler>());
static_assert(value_only<named_loop_scheduler, ex::env<>>);
static_assert(value_only<named_loop_scheduler, never_env>);
static_assert(value_only<named_loop_scheduler, ex::env<>, stop_env>);
static_assert(pair_availability<ex::set_stopped_t, true, true,
                                named_loop_scheduler, stop_env>());
static_assert(pair_availability<ex::set_stopped_t, true, true,
                                named_loop_scheduler, stop_env, inplace_env>());
static_assert(pair_availability<ex::set_error_t, false, false,
                                named_loop_scheduler, stop_env, inplace_env>());
static_assert(pair_availability<ex::set_stopped_t, false, false,
                                named_loop_scheduler, invalid_token_env>());

static_assert(value_only<manual_scheduler>);
static_assert(value_only<manual_scheduler, ex::env<>>);
static_assert(value_only<manual_scheduler, never_env>);
static_assert(value_only<manual_scheduler, stop_env>);
static_assert(value_only<manual_scheduler, stop_env, inplace_env>);
static_assert(value_only<ex::inline_scheduler, ex::env<>>);
static_assert(value_only<ex::inline_scheduler, never_env>);
static_assert(value_only<ex::inline_scheduler, stop_env>);
static_assert(value_only<ex::inline_scheduler, stop_env, inplace_env>);
static_assert(
    pair_availability<ex::set_value_t, false, false, ex::inline_scheduler>());
static_assert(pair_availability<ex::set_stopped_t, true, true, loop_scheduler,
                                ex::env<>>());
static_assert(pair_availability<ex::set_error_t, false, false, loop_scheduler,
                                stop_env, inplace_env>());

template <class S>
constexpr bool full_value_only_matrix =
    value_only<S> && value_only<S, ex::env<>> && value_only<S, never_env> &&
    value_only<S, stop_env> && value_only<S, stop_env, inplace_env>;

static_assert(full_value_only_matrix<ex::task_pool_scheduler>);
static_assert(full_value_only_matrix<ex::vector_scheduler>);

using masked_loop = ex::detail::unstoppable_scheduler<named_loop_scheduler>;
using twice_masked_loop = ex::detail::unstoppable_scheduler<masked_loop>;
using masked_source = ex::schedule_result_t<masked_loop>;
static_assert(ex::sender_in<masked_source, stop_env>);
static_assert(!ex::sends_stopped<masked_source, stop_env>);
static_assert(full_value_only_matrix<masked_loop>);
static_assert(pair_availability<ex::set_stopped_t, false, false,
                                twice_masked_loop, stop_env>());

using masked_sender = decltype(ex::unstoppable(
    ex::schedule(std::declval<named_loop_scheduler>())));
static_assert(ex::sender_in<masked_sender, stop_env>);
static_assert(!ex::sends_stopped<masked_sender, stop_env>);
static_assert(!has_completion_scheduler<ex::set_stopped_t,
                                        ex::env_of_t<masked_sender>, stop_env>);
static_assert(!has_completion_domain<ex::set_stopped_t,
                                     ex::env_of_t<masked_sender>, stop_env>);

static_assert(ex::scheduler<loop_scheduler>);
static_assert(ex::sender_in<task_sender>);
static_assert(ex::sender_in<vector_sender>);
static_assert(!ex::sender_in<task_sender, invalid_token_env>);
static_assert(has_scheduler_adapter<sf::cpu::task_scheduler>);
static_assert(has_scheduler_adapter<sf::cpu::vector_scheduler>);
static_assert(!ex::scheduler<ex::env_of_t<task_sender>>);
static_assert(!has_completion_scheduler<
              ex::set_value_t, ex::env_of_t<vector_sender>, ex::env<>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<native_loop_sender>,
                 ex::completion_signatures<ex::set_value_t(),
                                           ex::set_error_t(std::exception_ptr),
                                           ex::set_stopped_t()>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<task_sender>,
                 ex::completion_signatures<
                     ex::set_value_t(), ex::set_error_t(ex::fixed_pool_error),
                     ex::set_stopped_t()>>);

enum class signal { none, value, stopped, full, busy, error };

struct report {
  std::atomic<signal> channel{signal::none};
  std::thread::id thread;
  std::binary_semaphore *entered = nullptr;
  std::binary_semaphore *permit = nullptr;
  void *owner = nullptr;
  void (*destroy)(void *) noexcept = nullptr;
};

template <class Token = ex::never_stop_token> struct receiver {
  using receiver_concept = ex::receiver_tag;

  report *result;
  Token token{};

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }

  void set_value() && noexcept { notify(signal::value); }
  void set_stopped() && noexcept { notify(signal::stopped); }
  void set_error(std::exception_ptr) && noexcept { notify(signal::error); }
  void set_error(ex::manual_timer_error) && noexcept { notify(signal::error); }
  void set_error(ex::fixed_pool_error error) && noexcept {
    notify(error == ex::fixed_pool_error::queue_full ? signal::full
                                                     : signal::busy);
  }

private:
  void notify(signal result_channel) noexcept {
    auto *output = result;

    output->thread = std::this_thread::get_id();
    if (output->channel.exchange(result_channel, std::memory_order_release) !=
        signal::none) {
      std::terminate();
    }
    if (output->destroy != nullptr) {
      output->destroy(output->owner);
    }
    if (output->entered != nullptr) {
      output->entered->release();
    }
    if (output->permit != nullptr && result_channel == signal::value) {
      output->permit->acquire();
    }
  }
};

struct receiver_copy_error {};

struct throwing_copy_receiver : receiver<> {
  explicit throwing_copy_receiver(report &output) noexcept
      : receiver{&output} {}
  throwing_copy_receiver(const throwing_copy_receiver &) {
    throw receiver_copy_error{};
  }
  throwing_copy_receiver(throwing_copy_receiver &&) noexcept = default;
};

bool lazy_throwing_capture() {
  ex::fixed_thread_pool pool(1, 1);
  auto source = ex::schedule(pool.get_scheduler());

  report output;
  throwing_copy_receiver receiver(output);

  static_assert(!noexcept(ex::connect(source, receiver)));

  static_assert(noexcept(ex::connect(source, std::move(receiver))));
  try {
    auto operation = ex::connect(source, receiver);
    static_cast<void>(operation);

    return false;
  } catch (receiver_copy_error) {
    return output.channel == signal::none;
  }
}

template <class S, class R>
void connect_retiring(S &&source, R receiver, auto &owner) {
  using Owner = std::remove_reference_t<decltype(owner)>;

  using State = typename Owner::element_type;

  auto &result = *receiver.result;
  owner = std::make_unique<State>(ex::detail::emplace_operation{[&] {
    return ex::connect(std::forward<S>(source), std::move(receiver));
  }});
  result.owner = &owner;
  result.destroy = [](void *storage) noexcept {
    static_cast<Owner *>(storage)->reset();
  };
}

bool borrowed_loop() {
  sf::native_detail::run_loop loop;
  auto source = ex::enqueue(loop.get_scheduler());

  report output;
  auto operation = ex::connect(source, receiver{&output});
  ex::start(operation);

  loop.finish();
  loop.run();

  return output.channel == signal::value &&
         output.thread == std::this_thread::get_id();
}

bool named_loop_agents_and_queries() {
  ex::run_loop loop;

  ex::run_loop other;

  const auto scheduler = loop.get_scheduler();

  const auto different = other.get_scheduler();

  std::stop_source stop;
  stop.request_stop();
  auto stoppable = stop_env{ex::get_stop_token, stop.get_token()};

  auto distinct = ex::env{ex::prop{ex::get_scheduler, different},
                          ex::prop{ex::get_start_scheduler, scheduler}};

  const auto inline_attrs = ex::get_env(ex::schedule(ex::inline_scheduler{}));
  if (ex::get_completion_scheduler<ex::set_value_t>(inline_attrs, distinct) !=
          different ||
      ex::get_start_scheduler(distinct) == different ||
      !coherent_tags(scheduler, stoppable) ||
      !coherent_tags(scheduler, ex::env<>{})) {
    return false;
  }

  report stopped;

  report borrowed_value;

  report owned_value;

  auto borrowed_source = ex::schedule(scheduler);

  const twice_masked_loop wrapped{masked_loop{scheduler}};
  if (!coherent_tags(wrapped, stoppable) ||
      ex::get_completion_scheduler<ex::set_value_t>(wrapped) != wrapped) {
    return false;
  }

  auto cancelled =
      ex::connect(borrowed_source, receiver{&stopped, stop.get_token()});
  auto borrowed = ex::connect(ex::unstoppable(borrowed_source),
                              receiver{&borrowed_value, stop.get_token()});
  auto owned = ex::connect(ex::schedule(wrapped),
                           receiver{&owned_value, stop.get_token()});

  ex::start(cancelled);
  ex::start(borrowed);
  ex::start(owned);

  loop.finish();
  std::thread driver([&] { loop.run(); });
  const auto driver_id = driver.get_id();
  driver.join();

  return stopped.channel == signal::stopped && stopped.thread == driver_id &&
         borrowed_value.channel == signal::value &&
         borrowed_value.thread == driver_id &&
         owned_value.channel == signal::value &&
         owned_value.thread == driver_id;
}

bool manual_agents_and_queries() {
  using Context = ex::manual_execution_context;

  Context first;

  Context second;

  const auto scheduler = first.get_scheduler();
  if (scheduler == second.get_scheduler() || !coherent_tags(scheduler) ||
      !coherent_tags(scheduler, ex::env<>{}) ||
      !coherent_tags(scheduler,
                     stop_env{ex::get_stop_token, std::stop_token{}})) {
    return false;
  }

  auto immediate = ex::schedule(scheduler);
  auto absolute = scheduler.schedule_at(first.now());
  auto relative = scheduler.schedule_after(Context::duration::zero());

  const auto matches = [&](const auto &source) {
    using Source = std::remove_cvref_t<decltype(source)>;

    using Attrs = ex::env_of_t<Source>;

    static_assert(ex::sender_in<Source, ex::env<>>);

    static_assert(!has_completion_scheduler<ex::set_error_t, Attrs, ex::env<>>);

    static_assert(!has_completion_domain<ex::set_stopped_t, Attrs, ex::env<>>);

    return ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(source)) ==
           scheduler;
  };
  if (!matches(immediate) || !matches(absolute) || !matches(relative))
    return false;

  report accepted;
  auto ready = ex::connect(std::move(absolute), receiver{&accepted});
  ex::start(ready);

  if (second.run_one() || accepted.channel != signal::none)
    return false;

  bool drove = false;
  std::thread driver([&] { drove = first.run_one(); });
  const auto driver_id = driver.get_id();
  driver.join();

  if (!drove || accepted.channel != signal::value ||
      accepted.thread != driver_id ||
      !first.advance_to(Context::time_point::max())) {
    return false;
  }

  report invalid;
  auto overflow = ex::connect(scheduler.schedule_after(Context::duration{1}),
                              receiver{&invalid});
  ex::start(overflow);

  first.finish();

  report closed;
  auto rejected = ex::connect(std::move(immediate), receiver{&closed});
  ex::start(rejected);

  const auto caller = std::this_thread::get_id();

  return invalid.channel == signal::error && invalid.thread == caller &&
         closed.channel == signal::stopped && closed.thread == caller;
}

bool loop_agents_and_queries() {
  ex::hosted_run_loop loop;

  ex::hosted_run_loop other;

  static_assert(std::same_as<decltype(other.get_scheduler()), loop_scheduler>);

  const auto scheduler = loop.get_scheduler();

  const auto different = other.get_scheduler();

  std::stop_source shared;
  auto stoppable = ex::prop{ex::get_stop_token, shared.get_token()};

  auto distinct = ex::env{ex::prop{ex::get_scheduler, different},
                          ex::prop{ex::get_start_scheduler, scheduler}};
  if (!coherent_tags(scheduler) || !coherent_tags(scheduler, ex::env<>{}) ||
      !coherent_tags(scheduler, stoppable) ||
      !coherent_tags(scheduler, distinct) || scheduler == different ||
      ex::get_completion_scheduler<ex::set_value_t>(
          ex::get_env(ex::schedule(scheduler))) != scheduler ||
      ex::get_forward_progress_guarantee(scheduler) !=
          ex::forward_progress_guarantee::weakly_parallel) {
    return false;
  }

  report ignored;
  {
    auto unused = ex::connect(ex::schedule(scheduler), receiver{&ignored});
    static_cast<void>(unused);
  }

  report queued;

  report value;

  report during_drain;

  bool fifo = false;
  auto nested = ex::schedule(scheduler) | ex::then([&]() noexcept {
                  fifo = value.channel == signal::value;
                });

  std::unique_ptr<ex::connect_result_t<decltype(nested), receiver<>>> third;
  connect_retiring(std::move(nested), receiver{&during_drain}, third);

  auto first = ex::connect(ex::schedule(scheduler),
                           receiver{&queued, shared.get_token()});
  auto second = ex::connect(ex::enqueue(loop.get_scheduler()) |
                                ex::then([&]() noexcept { ex::start(*third); }),
                            receiver{&value});

  ex::start(first);
  ex::start(second);

  shared.request_stop();

  loop.finish();
  std::thread driver([&] { loop.run(); });
  const auto driver_id = driver.get_id();
  driver.join();

  return ignored.channel == signal::none && queued.channel == signal::stopped &&
         value.channel == signal::value &&
         during_drain.channel == signal::value && !third && fifo &&
         queued.thread == driver_id && value.thread == driver_id &&
         during_drain.thread == driver_id &&
         driver_id != std::this_thread::get_id();
}

template <bool VectorFirst> bool pool_capacity_and_stop() {
  ex::fixed_thread_pool pool(1, 1);
  const auto schedulers =
      std::tuple{pool.get_scheduler(), pool.get_vector_scheduler()};
  const auto primary = std::get<VectorFirst ? 1 : 0>(schedulers);
  const auto secondary = std::get<VectorFirst ? 0 : 1>(schedulers);

  std::binary_semaphore entered(0);

  std::binary_semaphore permit(0);

  report blocking;

  blocking.entered = &entered;
  blocking.permit = &permit;

  using State =
      ex::connect_result_t<decltype(ex::enqueue(primary)), receiver<>>;

  std::unique_ptr<State> active;
#ifdef TEST_NATIVE_CPU_GATE
  execution_test::cpu_publications observed;
#endif
  for (int attempt = 0; attempt != 128; ++attempt) {
    blocking.channel.store(signal::none, std::memory_order_relaxed);
    active = std::make_unique<State>(ex::detail::emplace_operation{[&] {
      return ex::connect(ex::enqueue(primary), receiver{&blocking});
    }});
#ifdef TEST_NATIVE_CPU_GATE
    observed.attempts = 0;

    execution_test::watch_cpu_publications(&observed);
#endif
    ex::start(*active);
#ifdef TEST_NATIVE_CPU_GATE
    execution_test::watch_cpu_publications(nullptr);
#endif
    if (!entered.try_acquire_for(2s)) {
      permit.release();

      pool.join();

      return false;
    }

    if (blocking.channel != signal::busy) {
      break;
    }

    std::this_thread::yield();
  }

  if (blocking.channel != signal::value) {
    permit.release();

    pool.join();

    return false;
  }

  bool busy_observed = true;
#ifdef TEST_NATIVE_CPU_GATE
  busy_observed = false;

  if (observed.fabric && observed.attempts == 1) {
    report busy;

    execution_test::cpu_publications rejected;
    auto contender = ex::connect(ex::enqueue(primary), receiver{&busy});
    execution_test::cpu_gate gate(observed.fabric);
    std::thread submitter([&] {
      execution_test::watch_cpu_publications(&rejected);
      ex::start(contender);
      execution_test::watch_cpu_publications(nullptr);
    });
    const auto caller = submitter.get_id();
    submitter.join();

    busy_observed = busy.channel == signal::busy && busy.thread == caller &&
                    rejected.attempts == 1 &&
                    rejected.fabric == observed.fabric;
  }
#endif

  std::stop_source stop;

  report queued;

  std::unique_ptr<ex::connect_result_t<decltype(ex::enqueue(secondary)),
                                       receiver<std::stop_token>>>
      queued_operation;

  connect_retiring(ex::enqueue(secondary), receiver{&queued, stop.get_token()},
                   queued_operation);
  ex::start(*queued_operation);
  const bool deferred = queued.channel == signal::none;

  report full;

  std::unique_ptr<State> overflow;

  connect_retiring(ex::enqueue(primary), receiver{&full}, overflow);
  ex::start(*overflow);
  stop.request_stop();

  report pre_stop;
  auto pre_stopped = ex::connect(ex::enqueue(secondary),
                                 receiver{&pre_stop, stop.get_token()});
  ex::start(pre_stopped);
  pool.finish();

  report closed;
  auto rejected = ex::connect(ex::enqueue(primary), receiver{&closed});
  ex::start(rejected);

  permit.release();

  pool.join();

  const auto caller = std::this_thread::get_id();

  return busy_observed && deferred && !overflow && !queued_operation &&
         blocking.thread != caller && full.channel == signal::full &&
         full.thread == caller && pre_stop.channel == signal::stopped &&
         pre_stop.thread == caller && closed.channel == signal::stopped &&
         closed.thread == caller && queued.channel == signal::stopped &&
         queued.thread == blocking.thread;
}

bool vector_success() {
  ex::fixed_thread_pool pool(1, 1);
  auto vector = pool.get_vector_scheduler();

  for (int attempt = 0; attempt != 128; ++attempt) {
    std::binary_semaphore entered(0);

    report released;

    released.entered = &entered;

    int delivered = 0;
    auto work = ex::enqueue(vector) | ex::then([&]() noexcept { ++delivered; });
    auto operation = ex::connect(std::move(work), receiver{&released});
    ex::start(operation);

    if (!entered.try_acquire_for(2s)) {
      pool.join();
      return false;
    }

    if (released.channel == signal::busy) {
      std::this_thread::yield();
      continue;
    }

    pool.join();

    return delivered == 1 && released.channel == signal::value &&
           released.thread != std::this_thread::get_id();
  }

  return false;
}

} // namespace

int main() {
  return borrowed_loop() && named_loop_agents_and_queries() &&
                 manual_agents_and_queries() && loop_agents_and_queries() &&
                 lazy_throwing_capture() && pool_capacity_and_stop<false>() &&
                 pool_capacity_and_stop<true>() && vector_success()
             ? 0
             : 1;
}

namespace {
template <class S, class Env>
concept has_signature_aliases = requires {
  typename ex::value_types_of_t<S, Env>;
  typename ex::error_types_of_t<S, Env>;
  typename std::bool_constant<ex::sends_stopped<S, Env>>;
};
static_assert(!has_signature_aliases<task_sender, invalid_token_env>);
static_assert(!has_signature_aliases<vector_sender, invalid_token_env>);
static_assert(!has_signature_aliases<native_loop_sender, invalid_token_env>);
static_assert(
    has_signature_aliases<ex::schedule_result_t<ex::task_scheduler>, stop_env>);
static_assert(!has_completion_scheduler<
              ex::set_stopped_t, ex::env_of_t<task_sender>, invalid_token_env>);
} // namespace
