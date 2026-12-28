#include <flow/execution.hpp>

#include <boost/ut.hpp>

#include "custom-stop.hpp"

#include <array>
#include <barrier>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <execution>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>

namespace {

namespace ex = flow::execution;
namespace fixture = execution_test;

using schedule_sender =
    decltype(ex::schedule(std::declval<ex::task_scheduler>()));
static_assert(ex::sender_in<schedule_sender, ex::env<>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<schedule_sender, ex::env<>>,
                 ex::completion_signatures<ex::set_value_t()>>);
using foreign_environment = ex::prop<ex::get_stop_token_t, std::stop_token>;
static_assert(ex::sender_in<schedule_sender, foreign_environment>);
static_assert(
    std::same_as<
        ex::completion_signatures_of_t<schedule_sender, foreign_environment>,
        ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t()>>);

template <class Q, class... E>
concept value_only_placement = requires(const Q &attributes, const E &...env) {
  {
    ex::get_completion_scheduler<ex::set_value_t>(attributes, env...)
  } noexcept -> std::same_as<ex::task_scheduler>;
  { ex::get_completion_domain<>(attributes, env...) } noexcept;
  requires(!requires {
    ex::get_completion_scheduler<ex::set_stopped_t>(attributes, env...);
  });
  requires(!requires {
    ex::get_completion_domain<ex::set_stopped_t>(attributes, env...);
  });
  requires(!requires {
    ex::get_completion_scheduler<ex::set_error_t>(attributes, env...);
  });
  requires(!requires {
    ex::get_completion_domain<ex::set_error_t>(attributes, env...);
  });
};

static_assert(value_only_placement<ex::task_scheduler>);
using never_environment = ex::prop<ex::get_stop_token_t, ex::never_stop_token>;
static_assert(value_only_placement<ex::task_scheduler &, never_environment>);
static_assert(value_only_placement<const ex::env_of_t<schedule_sender> &,
                                   never_environment>);
static_assert(value_only_placement<ex::env_of_t<schedule_sender>, ex::env<>>);
static_assert(value_only_placement<ex::task_scheduler, foreign_environment>);
static_assert(
    value_only_placement<ex::env_of_t<schedule_sender>, foreign_environment>);
static_assert(
    value_only_placement<ex::task_scheduler, ex::env<>, foreign_environment>);
static_assert(value_only_placement<ex::env_of_t<schedule_sender>, ex::env<>,
                                   foreign_environment>);

void require(bool condition, const char *why) {
  if (!condition) {
    std::fprintf(stderr, "%s\n", why);
    std::abort();
  }
}

struct arena {
  struct block {
    void *address = nullptr;
    std::size_t bytes = 0;
    std::size_t alignment = 0;
  };
  std::mutex mutex;
  std::array<block, 16> outstanding{};
  unsigned attempts = 0;
  unsigned allocations = 0;
  unsigned frees = 0;
  unsigned fail_at = 0;
};

template <class T> struct allocator {
  using value_type = T;
  using is_always_equal = std::false_type;
  arena *state;
  explicit allocator(arena &a) noexcept : state(&a) {}
  template <class U>
  allocator(const allocator<U> &other) noexcept : state(other.state) {}

  T *allocate(std::size_t n) const {
    const std::lock_guard lock(state->mutex);
    if (++state->attempts == state->fail_at)
      throw std::bad_alloc{};

    auto *p = std::allocator<T>{}.allocate(n);
    require(reinterpret_cast<std::uintptr_t>(p) % alignof(T) == 0,
            "allocator returned misaligned storage");
    for (auto &entry : state->outstanding) {
      if (!entry.address) {
        entry = {p, n * sizeof(T), alignof(T)};
        ++state->allocations;

        return p;
      }
    }

    std::abort();
  }

  void deallocate(T *p, std::size_t n) const noexcept {
    const std::lock_guard lock(state->mutex);

    for (auto &entry : state->outstanding) {
      if (entry.address == p) {
        require(entry.bytes == n * sizeof(T) && entry.alignment == alignof(T),
                "allocator rebind mismatch");
        entry = {};
        ++state->frees;
        std::allocator<T>{}.deallocate(p, n);

        return;
      }
    }

    require(false, "wrong allocator instance or double free");
  }
  template <class U> bool operator==(const allocator<U> &other) const noexcept {
    return state == other.state;
  }
};

enum class disposition : unsigned char { none, value, stopped, error };

struct result {
  unsigned calls = 0;
  disposition channel = disposition::none;
  std::exception_ptr error;
  std::thread::id agent;
  void *owner = nullptr;
  void (*retire)(void *) noexcept = nullptr;
};

template <class Token> struct receiver {
  using receiver_concept = ex::receiver_tag;
  result *out;
  Token token;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_value() && noexcept { finish(disposition::value); }
  void set_stopped() && noexcept { finish(disposition::stopped); }
  void set_error(std::exception_ptr error) && noexcept {
    out->error = std::move(error);
    finish(disposition::error);
  }
  void finish(disposition channel) noexcept {
    auto *r = out;
    r->channel = channel;
    r->agent = std::this_thread::get_id();

    ++r->calls;
    if (r->retire)
      r->retire(r->owner);
    // Do not touch *this: completion can destroy it.
  }
};

template <class Scheduler>
using scratch_receiver = ex::detail::parallel_bulk_receiver<
    receiver<ex::never_stop_token>,
    ex::detail::parallel_bulk_data<int, Scheduler>>;
static_assert(scratch_receiver<ex::task_scheduler>::scratch_bytes == 0);
static_assert(scratch_receiver<ex::parallel_scheduler>::scratch_bytes == 512);
static_assert(sizeof(scratch_receiver<ex::task_scheduler>) <
              sizeof(scratch_receiver<ex::parallel_scheduler>));

template <class Sender, class Token>
auto make_operation(Sender &&source, Token token, result &out) {
  using Operation = ex::connect_result_t<Sender, receiver<Token>>;

  return std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
    return ex::connect(std::forward<Sender>(source),
                       receiver<Token>{&out, token});
  }});
}

template <class Operation>
void arm(std::unique_ptr<Operation> &op, result &out) {
  out.owner = &op;
  out.retire = [](void *p) noexcept {
    static_cast<std::unique_ptr<Operation> *>(p)->reset();
  };
}

using storage_allocator = allocator<std::byte>;

struct invalid_allocator_env {
  int query(ex::get_scheduler_allocator_t) const noexcept;
  storage_allocator query(ex::get_allocator_t) const noexcept;
};

struct throwing_allocator_env {
  storage_allocator query(ex::get_scheduler_allocator_t) const;
  storage_allocator query(ex::get_allocator_t) const noexcept;
};

struct invalid_fallback_env {
  int query(ex::get_allocator_t) const noexcept;
};

struct mutable_allocator_env {
  storage_allocator query(ex::get_scheduler_allocator_t) & noexcept;
};

template <class E>
concept has_scheduler_allocator =
    requires(E &&ev) { ex::get_scheduler_allocator(std::forward<E>(ev)); };

static_assert(ex::forwarding_query(ex::get_scheduler_allocator));
static_assert(!has_scheduler_allocator<ex::env<>>);
static_assert(!has_scheduler_allocator<invalid_allocator_env>);
static_assert(!has_scheduler_allocator<invalid_fallback_env>);
static_assert(!has_scheduler_allocator<throwing_allocator_env>);
static_assert(!has_scheduler_allocator<mutable_allocator_env &>);

using standard_allocator = std::allocator<int>;
using borrowed = ex::prop<ex::get_scheduler_allocator_t, standard_allocator &>;
using read_only = ex::prop<ex::get_scheduler_allocator_t, standard_allocator>;
using fallback = ex::prop<ex::get_allocator_t, standard_allocator>;

struct value_allocator_env {
  standard_allocator query(ex::get_scheduler_allocator_t) const noexcept {
    return {};
  }
};

struct movable_allocator_env {
  standard_allocator &value;
  standard_allocator &&query(ex::get_allocator_t) const noexcept {
    return std::move(value);
  }
};

struct incomplete_allocator;
struct incomplete_allocator_env {
  incomplete_allocator &query(ex::get_scheduler_allocator_t) const noexcept;
};

struct qualified_allocator_env {
  const standard_allocator query(ex::get_scheduler_allocator_t) const noexcept;
  standard_allocator query(ex::get_allocator_t) const noexcept;
};

static_assert(
    std::same_as<decltype(ex::get_scheduler_allocator(value_allocator_env{})),
                 standard_allocator>);
static_assert(std::same_as<decltype(ex::get_scheduler_allocator(
                               std::declval<movable_allocator_env>())),
                           standard_allocator &&>);
static_assert(std::same_as<
              decltype(ex::get_scheduler_allocator(std::declval<borrowed>())),
              standard_allocator &>);
static_assert(!has_scheduler_allocator<read_only>);
static_assert(!has_scheduler_allocator<fallback>);
static_assert(!has_scheduler_allocator<qualified_allocator_env>);
static_assert(!has_scheduler_allocator<incomplete_allocator_env>);
static_assert(std::invocable<ex::get_allocator_t, fallback>);

using dedicated = ex::prop<ex::get_scheduler_allocator_t, storage_allocator>;
using ordinary = ex::prop<ex::get_allocator_t, storage_allocator>;
static_assert(!std::invocable<ex::get_allocator_t, dedicated>);
static_assert(std::is_nothrow_invocable_v<ex::get_scheduler_allocator_t,
                                          const dedicated &>);
static_assert(std::same_as<
              decltype(ex::get_scheduler_allocator(std::declval<dedicated>())),
              const storage_allocator &>);
static_assert(std::same_as<
              decltype(ex::get_scheduler_allocator(std::declval<ordinary &>())),
              const storage_allocator &>);

template <class E> struct task_receiver {
  using receiver_concept = ex::receiver_tag;
  receiver<ex::never_stop_token> target;
  E environment;

  const E &get_env() const noexcept { return environment; }
  void set_value() && noexcept { std::move(target).set_value(); }
  void set_stopped() && noexcept { std::move(target).set_stopped(); }
  void set_error(std::exception_ptr error) && noexcept {
    std::move(target).set_error(std::move(error));
  }
};

template <class Task, class E>
void run_task(Task work, E environment, disposition expected) {
  result out;
  using Operation = ex::connect_result_t<Task, task_receiver<E>>;
  auto op = std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
    return ex::connect(std::move(work),
                       task_receiver<E>{{&out, {}}, std::move(environment)});
  }});

  arm(op, out);
  ex::start(*op);
  require(!op && out.calls == 1 && out.channel == expected,
          "task failed to retire synchronously");
}

enum class choice : unsigned char { both, scheduler, alloc, empty, none };

template <choice First> struct selectable : ex::inline_scheduler {
  static inline std::array<unsigned, 4> calls{};

  selectable(ex::inline_scheduler, storage_allocator)
    requires(First == choice::both)
  {
    ++calls[0];
  }

  explicit selectable(ex::inline_scheduler)
    requires(First <= choice::scheduler)
  {
    ++calls[1];
  }

  explicit selectable(storage_allocator)
    requires(First <= choice::alloc)
  {
    ++calls[2];
  }

  selectable()
    requires(First <= choice::empty)
  {
    ++calls[3];
  }
};

template <choice First> struct task_options {
  using start_scheduler_type = selectable<First>;
};

template <choice First> ex::task<void, task_options<First>> selected_task() {
  co_return;
}

template <class Task, class E>
concept task_connects = requires(Task &&t, task_receiver<E> r) {
  ex::connect(std::move(t), std::move(r));
};

static_assert(
    !task_connects<decltype(selected_task<choice::none>()), ex::env<>>);
static_assert(!task_connects<decltype(selected_task<choice::both>()),
                             invalid_allocator_env>);
static_assert(!task_connects<decltype(selected_task<choice::both>()),
                             invalid_fallback_env>);
static_assert(
    !task_connects<decltype(selected_task<choice::both>()), read_only>);
static_assert(
    !task_connects<decltype(selected_task<choice::both>()), fallback>);
static_assert(
    task_connects<decltype(selected_task<choice::alloc>()), ordinary>);

template <choice First> void check_constructor() {
  arena a;
  auto &calls = selectable<First>::calls;
  calls = {};

  run_task(
      selected_task<First>(),
      ex::env{ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}},
              dedicated{ex::get_scheduler_allocator, storage_allocator{a}}},
      disposition::value);

  std::array<unsigned, 4> expected{};
  expected[static_cast<std::size_t>(First)] = 1;
  require(calls == expected, "wrong task scheduler constructor");
}

struct exact_environment {
  selectable<choice::both> scheduler;
  const auto &query(ex::get_start_scheduler_t) const noexcept {
    return scheduler;
  }

  template <class T = void>
  auto query(ex::get_scheduler_allocator_t) const noexcept {
    static_assert(!std::same_as<T, void>, "unreachable allocator query");
  }
};

ex::task<> erased_task() {
  const auto stop = co_await ex::read_env(ex::get_stop_token);
  if (stop.stop_requested())
    co_await ex::just_stopped();
}

void receiver_allocator(bool cancelled) {
  arena general, special;
  ex::inplace_stop_source source;
  if (cancelled)
    source.request_stop();

  auto ev = ex::env{ex::prop{ex::get_start_scheduler, ex::inline_scheduler{}},
                    ex::prop{ex::get_stop_token, source.get_token()},
                    ordinary{ex::get_allocator, storage_allocator{general}}};

  run_task(erased_task(),
           ex::env{ev, dedicated{ex::get_scheduler_allocator,
                                 storage_allocator{special}}},
           cancelled ? disposition::stopped : disposition::value);
  require(general.attempts == 0 && special.allocations > 0 &&
              special.allocations == special.frees,
          "scheduler allocator selection or lifetime");

  run_task(erased_task(), ev,
           cancelled ? disposition::stopped : disposition::value);
  require(general.allocations > 0 && general.allocations == general.frees,
          "ordinary allocator fallback or lifetime");
}

template <class Token>
void inline_case(const ex::task_scheduler &s, arena &a, const Token &token,
                 unsigned allocations, disposition expected) {
  const auto initial = a.allocations;
  const auto freed = a.frees;

  result out;
  auto op = make_operation(ex::schedule(s), token, out);
  arm(op, out);
  require(out.calls == 0, "completion during connect");

  require(a.allocations - initial == allocations, "connect allocation count");
  const auto attempts = a.attempts;
  ex::start(*op);
  require(!op && out.calls == 1 && out.channel == expected,
          "inline retirement");
  require(out.agent == std::this_thread::get_id(), "inline completion agent");

  require(a.attempts == attempts, "schedule allocated during start");
  require(a.frees - freed == allocations, "operation allocations not freed");
}

struct connect_failure : std::exception {};

struct fixture_scheduler {
  using scheduler_concept = ex::scheduler_tag;

  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::forward_progress_guarantee::weakly_parallel;
  }
  bool operator==(const fixture_scheduler &) const noexcept = default;
};

struct throwing_scheduler : fixture_scheduler {
  struct sender {
    using sender_concept = ex::sender_tag;

    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      return ex::completion_signatures<ex::set_value_t()>{};
    }

    struct operation {
      using operation_state_concept = ex::operation_state_tag;
      void start() & noexcept { std::abort(); }
    };

    template <class R> operation connect(const R &) const {
      static_assert(
          ex::unstoppable_token<ex::stop_token_of_t<ex::env_of_t<R>>>);

      throw connect_failure{};
    }
  };

  sender schedule() const noexcept { return {}; }
};

struct observing_loop_scheduler : fixture_scheduler {
  using LoopScheduler =
      decltype(std::declval<ex::run_loop &>().get_scheduler());
  LoopScheduler loop;

  struct sender {
    using sender_concept = ex::sender_tag;
    LoopScheduler loop;

    template <class Self, class E>
      requires ex::sender_in<ex::schedule_result_t<LoopScheduler>, E>
    static consteval auto get_completion_signatures() {
      return ex::completion_signatures_of_t<
          decltype(ex::schedule(std::declval<LoopScheduler>())), E>{};
    }

    template <class R> auto connect(R receiver) const {
      static_assert(std::same_as<ex::stop_token_of_t<ex::env_of_t<R>>,
                                 ex::inplace_stop_token>);

      return ex::connect(ex::schedule(loop), std::move(receiver));
    }
  };

  sender schedule() const noexcept { return {loop}; }
  bool operator==(const observing_loop_scheduler &) const noexcept = default;
};

struct inline_stop_scheduler : fixture_scheduler {
  struct sender {
    using sender_concept = ex::sender_tag;

    template <class Self, class E>
      requires requires { typename ex::stop_token_of_t<E>; }
    static consteval auto get_completion_signatures() {
      if constexpr (ex::unstoppable_token<ex::stop_token_of_t<E>>)
        return ex::completion_signatures<ex::set_value_t()>{};
      else
        return ex::completion_signatures<ex::set_value_t(),
                                         ex::set_stopped_t()>{};
    }

    template <class R> struct operation {
      using operation_state_concept = ex::operation_state_tag;
      R receiver;

      void start() & noexcept {
        using Token = ex::stop_token_of_t<ex::env_of_t<R>>;
        if constexpr (!ex::unstoppable_token<Token>) {
          if (ex::get_stop_token(ex::get_env(receiver)).stop_requested()) {
            ex::set_stopped(std::move(receiver));
            return;
          }
        }

        ex::set_value(std::move(receiver));
      }
    };

    template <class R> auto connect(R receiver) const {
      return operation<R>{std::move(receiver)};
    }
  };

  sender schedule() const noexcept { return {}; }
};

void inline_erased_stop() {
  arena storage;
  const ex::task_scheduler scheduler(inline_stop_scheduler{},
                                     allocator<std::byte>{storage});

  std::stop_source stop;
  stop.request_stop();
  inline_case(scheduler, storage, stop.get_token(), 2, disposition::stopped);
}

void throwing_connect() {
  arena a;

  std::stop_source stop;

  fixture::stop_observation observation;

  result out;
  {
    const ex::task_scheduler scheduler(throwing_scheduler{},
                                       allocator<std::byte>{a});

    bool threw = false;

    try {
      auto op = make_operation(
          ex::schedule(scheduler),
          fixture::custom_stop_token(stop.get_token(), &observation), out);
    } catch (const connect_failure &) {
      threw = true;
    }

    require(threw && out.calls == 0, "underlying connect failure timing");

    require(observation.registrations == 1 && observation.retirements == 1,
            "underlying connect failure did not retire the callback");
  }

  require(a.allocations == a.frees, "underlying connect failure leaked");
}

void allocation_and_failure() {
  arena first, second;
  {
    const ex::task_scheduler scheduler(ex::inline_scheduler{},
                                       allocator<std::byte>{first});

    const ex::task_scheduler other(ex::inline_scheduler{},
                                   allocator<std::byte>{second});
    require(scheduler == other, "allocator changed scheduler equality");
    auto copy = scheduler;

    std::stop_source foreign;

    ex::inplace_stop_source direct;

    inline_case(copy, first, ex::never_stop_token{}, 1, disposition::value);
    inline_case(copy, first, direct.get_token(), 1, disposition::value);
    inline_case(copy, first, std::stop_token{}, 1, disposition::value);
    inline_case(copy, first, foreign.get_token(), 2, disposition::value);
    foreign.request_stop();
    inline_case(copy, first, foreign.get_token(), 2, disposition::stopped);

    direct.request_stop();
    inline_case(copy, first, direct.get_token(), 1, disposition::stopped);

    require(second.allocations == 1, "allocator identity was lost");

    std::stop_source other_stop;
    inline_case(other, second, other_stop.get_token(), 2, disposition::value);

    std::stop_source stop;

    for (unsigned fail : {1u, 2u}) {
      fixture::stop_observation observation;
      fixture::custom_stop_token token(stop.get_token(), &observation);

      const auto live = first.allocations - first.frees;
      first.fail_at = first.attempts + fail;

      result out;

      bool threw = false;

      try {
        auto op = make_operation(ex::schedule(copy), token, out);
      } catch (const std::bad_alloc &) {
        threw = true;
      }

      require(threw && !out.calls && first.allocations - first.frees == live,
              "connect failure leaked or completed");

      require(observation.registrations == fail - 1 &&
                  observation.retirements == fail - 1,
              "connect rollback did not deregister");

      first.fail_at = 0;
    }

    // Destroy an unstarted operation: callback registration is removed once.
    fixture::stop_observation observation;

    result out;
    {
      auto op = make_operation(
          ex::schedule(copy),
          fixture::custom_stop_token(stop.get_token(), &observation), out);

      require(observation.registrations == 1, "missing registration");
    }

    require(out.calls == 0 && observation.retirements == 1,
            "unstarted retirement");

    fixture::stop_observation during{0, 0, &stop};
    inline_case(copy, first,
                fixture::custom_stop_token(stop.get_token(), &during), 2,
                disposition::stopped);

    require(during.registrations == 1 && during.retirements == 1,
            "synchronous registration stop");
  }

  require(first.allocations == first.frees &&
              second.allocations == second.frees,
          "scheduler allocator leak");
}

void queued_stop(bool racing) {
  arena a;

  ex::run_loop loop;

  std::stop_source stop;

  fixture::stop_observation observation;

  result out;
  // Sender, scheduler and caller's allocator object die before start.
  auto op = [&] {
    ex::task_scheduler s(observing_loop_scheduler{{}, loop.get_scheduler()},
                         allocator<std::byte>{a});

    return make_operation(
        ex::schedule(s),
        fixture::custom_stop_token(stop.get_token(), &observation), out);
  }();
  arm(op, out);
  ex::start(*op);

  loop.finish();

  std::barrier gate(2);
  std::jthread driver([&] {
    gate.arrive_and_wait();

    loop.run();
  });

  if (!racing)
    stop.request_stop();

  gate.arrive_and_wait();

  if (racing)
    stop.request_stop();

  driver.join();

  require(!op && out.calls == 1 &&
              (out.channel == disposition::stopped ||
               (racing && out.channel == disposition::value)),
          "queued completion");

  require(observation.registrations == 1 && observation.retirements == 1,
          "queued callback retirement");

  require(a.allocations == 3 && a.frees == 3, "queued allocator lifetime");
}

// Exercise synchronous self-retirement from the *foreign callback stack*.
// The actual task_stop_request must keep the allocator-owned source alive
// even after both registered callbacks and the outer binding are destroyed.
struct bridge_owner {
  using binding_type =
      ex::detail::task_stop_binding<ex::inplace_stop_source, std::stop_token>;
  struct notify {
    std::unique_ptr<bridge_owner> *owner;
    arena *state;
    bool *retired;
    void operator()() const noexcept {
      auto *p = owner;

      auto *a = state;

      auto *done = retired;

      p->reset();

      require(a->allocations == 1 && a->frees == 0,
              "source freed while request_stop is active");

      *done = true;
    }
  };

  binding_type binding;
  std::optional<ex::inplace_stop_callback<notify>> child_callback;

  bridge_owner(const std::stop_token &token, arena &a)
      : binding(token, ex::detail::task_stop_source_factory, [&a] {
          return std::allocate_shared<ex::inplace_stop_source>(
              allocator<std::byte>{a});
        }) {}
};

struct counted_never_stop_token : ex::never_stop_token {
  unsigned *copies;
  explicit counted_never_stop_token(unsigned &count) noexcept
      : copies(&count) {}
  counted_never_stop_token(const counted_never_stop_token &other) noexcept
      : copies(other.copies) {
    ++*copies;
  }
  counted_never_stop_token &
  operator=(const counted_never_stop_token &) noexcept = default;
};

void callback_self_retirement() {
  unsigned copies = 0;
  const counted_never_stop_token never(copies);
  const ex::detail::task_stop_binding<ex::inplace_stop_source,
                                      counted_never_stop_token>
      inactive(never, ex::detail::task_stop_source_factory,
               [] { std::abort(); });
  require(copies == 0 && !inactive.token().stop_possible(),
          "never-stop factory path changed token handling");

  arena a;

  std::stop_source stop;

  bool retired = false;

  auto owner = std::make_unique<bridge_owner>(stop.get_token(), a);
  owner->child_callback.emplace(owner->binding.token(),
                                bridge_owner::notify{&owner, &a, &retired});

  stop.request_stop();

  require(!owner && retired && a.allocations == 1 && a.frees == 1,
          "source not released at request_stop return");
}

template <bool Chunked> void bulk_case(bool pre_stopped) {
  arena a;
  {
    ex::task_scheduler s(ex::inline_scheduler{}, allocator<std::byte>{a});

    std::stop_source stop;
    if (pre_stopped)
      stop.request_stop();

    fixture::stop_observation observation;

    std::array<unsigned, 3> visits{};
    const auto visit = [&](int index) noexcept {
      require(index >= 0 && index < 3, "bulk index out of bounds");
      ++visits[static_cast<std::size_t>(index)];
    };
    result out;
    auto bulk = [&] {
      if constexpr (Chunked) {
        return ex::schedule(s) |
               ex::bulk_chunked(std::execution::par, 3,
                                [&](int begin, int end) noexcept {
                                  for (int i = begin; i < end; ++i)
                                    visit(i);
                                });
      } else {
        return ex::schedule(s) |
               ex::bulk_unchunked(std::execution::par, 3, visit);
      }
    }();
    const auto before = a.allocations;
    auto op = make_operation(
        std::move(bulk),
        fixture::custom_stop_token(stop.get_token(), &observation), out);
    arm(op, out);
    // Outer bulk proxy binding + predecessor binding + typed predecessor.
    require(a.allocations - before == 3 && observation.registrations == 2 &&
                out.calls == 0,
            "bulk connect allocator propagation");
    ex::start(*op);
    const unsigned expected_visits = pre_stopped ? 0 : 1;
    const auto channel =
        pre_stopped ? disposition::stopped : disposition::value;
    require(!op && out.calls == 1 && out.channel == channel &&
                visits == std::array{expected_visits, expected_visits,
                                     expected_visits},
            "bulk completion or coverage");
    require(a.allocations - before == (pre_stopped ? 3 : 4) &&
                observation.retirements == 2,
            "bulk preparation or retirement");
  }

  require(a.allocations == a.frees, "bulk allocator leak");
}

struct predecessor_failure : std::exception {};

template <class Error> bool has_error(const std::exception_ptr &error) {
  if (!error)
    return false;
  try {
    std::rethrow_exception(error);
  } catch (const Error &) {
    return true;
  } catch (...) {
    return false;
  }
}

void bulk_failures() {
  arena a;

  std::stop_source stop;

  const auto unexpected_item = [](int) noexcept { std::abort(); };
  {
    const ex::task_scheduler s(ex::inline_scheduler{}, allocator<std::byte>{a});

    for (unsigned fail : {1u, 2u, 4u}) {
      fixture::stop_observation observation;

      result out;

      a.fail_at = a.attempts + fail;

      auto work = ex::schedule(s) |
                  ex::bulk_unchunked(std::execution::par, 1, unexpected_item);

      bool connect_failed = false;

      try {
        auto op = make_operation(
            std::move(work),
            fixture::custom_stop_token(stop.get_token(), &observation), out);
        arm(op, out);

        require(fail == 4 && out.calls == 0, "bulk failure during connect");

        ex::start(*op);
        require(!op && out.calls == 1 && out.channel == disposition::error &&
                    has_error<std::bad_alloc>(out.error),
                "typed bulk allocation did not complete with error");
      } catch (const std::bad_alloc &) {
        connect_failed = true;
      }

      require(connect_failed == (fail < 4) &&
                  out.calls == static_cast<unsigned>(fail == 4) &&
                  observation.registrations == (fail == 4 ? 2 : fail - 1) &&
                  observation.retirements == observation.registrations &&
                  a.allocations - a.frees == 1,
              "bulk allocation failure leaked or completed at the wrong time");

      a.fail_at = 0;
    }

    auto work = ex::schedule(s) |
                ex::then([] { throw predecessor_failure{}; }) |
                ex::bulk_unchunked(std::execution::par, 1, unexpected_item);

    result out;
    auto op = make_operation(std::move(work), stop.get_token(), out);
    arm(op, out);

    const auto attempts = a.attempts;

    ex::start(*op);
    require(!op && out.calls == 1 && out.channel == disposition::error &&
                has_error<predecessor_failure>(out.error) &&
                a.attempts == attempts,
            "bulk did not forward predecessor error");
  }

  require(a.allocations == a.frees, "bulk failure leaked");
}

} // namespace

int main() {
  using namespace boost::ut;

  "task_scheduler_construction"_test = [] {
    check_constructor<choice::both>();
    check_constructor<choice::scheduler>();
    check_constructor<choice::alloc>();
    check_constructor<choice::empty>();

    arena a;
    selectable<choice::alloc>::calls = {};
    run_task(selected_task<choice::alloc>(),
             ordinary{ex::get_allocator, storage_allocator{a}},
             disposition::value);
    expect(selectable<choice::alloc>::calls == std::array{0u, 0u, 1u, 0u});

    exact_environment ev{};
    auto &calls = selectable<choice::both>::calls;
    calls = {};
    run_task(selected_task<choice::both>(), ev, disposition::value);
    expect(calls == std::array<unsigned, 4>{});
  };

  "task_receiver_allocator"_test = [] {
    receiver_allocator(false);
    receiver_allocator(true);
  };

  "allocation_and_failure"_test = [] { allocation_and_failure(); };

  "inline_erased_stop"_test = [] { inline_erased_stop(); };

  "queued_stop"_test = [] { queued_stop(false); };

  "queued_stop_racing"_test = [] {
    for (unsigned i = 0; i != 32; ++i)
      queued_stop(true);
  };

  "throwing_connect"_test = [] { throwing_connect(); };

  "callback_self_retirement"_test = [] { callback_self_retirement(); };

  "bulk_untyped"_test = [] { bulk_case<false>(false); };

  "bulk_typed"_test = [] { bulk_case<true>(false); };

  "bulk_typed_pre_stopped"_test = [] { bulk_case<true>(true); };

  "bulk_failures"_test = [] { bulk_failures(); };
  return cfg<override>.run();
}
