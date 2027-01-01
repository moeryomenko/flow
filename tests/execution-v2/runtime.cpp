#include "../runtime/consumer/provider/runtime-fixture.hpp"
#include "native-gates.hpp"

#include <flow/execution/runtime.hpp>

#include "custom-stop.hpp"
#include <array>
#include <atomic>
#include <boost/ut.hpp>
#include <chrono>
#include <concepts>
#include <cstdio>
#include <fcntl.h>
#include <memory>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <sys/mman.h>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <variant>

namespace {

struct submission_pause {
  std::binary_semaphore published{0};
  std::binary_semaphore resume{0};
  void *state = nullptr;
};

thread_local submission_pause *pause_after_publication = nullptr;

} // namespace

extern "C" void
__real__ZN4flow14runtime_detail5state7wake_ioEv(void *) noexcept;
extern "C" void
__wrap__ZN4flow14runtime_detail5state7wake_ioEv(void *state) noexcept {
  __real__ZN4flow14runtime_detail5state7wake_ioEv(state);
  if (auto *pause = std::exchange(pause_after_publication, nullptr)) {
    pause->state = state;
    pause->published.release();
    provider_test::check(
        pause->resume.try_acquire_for(std::chrono::seconds{5}));
  }
}

namespace {

namespace sf = flow;
namespace fl = sf::graph;
namespace ex = flow::execution;

using provider_test::check;
using namespace std::chrono_literals;

template <class Sch>
concept adapted_scheduler =
    requires(const Sch &scheduler) { ex::as_scheduler(scheduler); };

struct invalid_token_env {
  int query(ex::get_stop_token_t) const noexcept;
};

using runtime_source =
    decltype(ex::submit_flow(std::declval<const sf::runtime &>(), {}));
using io_source =
    decltype(ex::enqueue(std::declval<const sf::io::scheduler &>()));
static_assert(!ex::sender<runtime_source &>);
static_assert(!std::copy_constructible<runtime_source>);
static_assert(!ex::sender_in<runtime_source, invalid_token_env>);
static_assert(!ex::sender_in<io_source, invalid_token_env>);
static_assert(adapted_scheduler<sf::io::scheduler>);
using io_scheduler =
    decltype(ex::as_scheduler(std::declval<sf::io::scheduler>()));
static_assert(ex::scheduler<io_scheduler>);

template <class Q, class Tag, class... E>
concept has_completion_scheduler = requires(Q &&q, const E &...e) {
  ex::get_completion_scheduler<Tag>(std::forward<Q>(q), e...);
};

template <class Q, class Tag, class... E>
concept has_completion_domain = requires(Q &&attributes, const E &...e) {
  ex::get_completion_domain<Tag>(std::forward<Q>(attributes), e...);
};

template <class Q, class... E>
constexpr bool rejects_io_affinity =
    !has_completion_scheduler<Q, ex::set_error_t, E...> &&
    !has_completion_scheduler<Q, ex::set_stopped_t, E...> &&
    !has_completion_domain<Q, ex::set_error_t, E...> &&
    !has_completion_domain<Q, ex::set_stopped_t, E...>;

using io_attributes = ex::env_of_t<ex::schedule_result_t<io_scheduler>>;
using stop_environment =
    decltype(ex::prop{ex::get_stop_token, std::stop_token{}});
using never_environment = ex::prop<ex::get_stop_token_t, ex::never_stop_token>;

using io_immediate = ex::schedule_result_t<io_scheduler>;
using io_at = decltype(std::declval<io_scheduler>().schedule_at(
    io_scheduler::clock::time_point{}));
using io_after = decltype(std::declval<io_scheduler>().schedule_after(
    io_scheduler::clock::duration{1}));

template <class S>
constexpr bool io_signature_and_environment =
    ex::sender_in<S, ex::env<>> && ex::sender_in<S, stop_environment> &&
    !ex::sender_in<S, invalid_token_env> &&
    std::same_as<ex::env_of_t<S>, io_attributes>;

static_assert(io_signature_and_environment<io_immediate>);
static_assert(io_signature_and_environment<io_at>);
static_assert(io_signature_and_environment<io_after>);
static_assert(ex::sends_stopped<io_at, stop_environment>);
static_assert(ex::sends_stopped<io_after, stop_environment>);

static_assert(rejects_io_affinity<io_scheduler>);
static_assert(rejects_io_affinity<io_attributes>);
static_assert(rejects_io_affinity<io_scheduler, ex::env<>>);
static_assert(rejects_io_affinity<io_attributes, ex::env<>>);
static_assert(rejects_io_affinity<io_scheduler &, never_environment>);
static_assert(rejects_io_affinity<const io_attributes &, never_environment>);
static_assert(rejects_io_affinity<const io_scheduler &, stop_environment>);
static_assert(rejects_io_affinity<io_attributes &, stop_environment>);
static_assert(rejects_io_affinity<io_scheduler, ex::env<>, stop_environment>);
static_assert(rejects_io_affinity<io_attributes, ex::env<>, stop_environment>);
using io_value_domain = decltype(ex::get_completion_domain<ex::set_value_t>(
    std::declval<io_scheduler>(), ex::env<>{}));
using io_void_domain = decltype(ex::get_completion_domain<>(
    std::declval<io_attributes>(), ex::env<>{}));
static_assert(std::same_as<io_value_domain, ex::default_domain>);
static_assert(std::same_as<io_void_domain, ex::default_domain>);

using raw_io_env = ex::env_of_t<io_source>;
static_assert(ex::sender_in<io_source>);
static_assert(std::same_as<raw_io_env, ex::env<>>);
static_assert(
    std::same_as<ex::completion_signatures_of_t<io_source>,
                 ex::completion_signatures<ex::set_value_t(),
                                           ex::set_error_t(sf::runtime_error),
                                           ex::set_stopped_t()>>);
static_assert(ex::sender_in<runtime_source>);
static_assert(
    std::same_as<
        ex::completion_signatures_of_t<runtime_source>,
        ex::completion_signatures<ex::set_value_t(sf::runtime_flow_report),
                                  ex::set_error_t(fl::flow_error),
                                  ex::set_error_t(sf::runtime_flow_failure),
                                  ex::set_stopped_t()>>);

template <class Op> std::thread::id start_from_submitter(Op &operation) {
  std::thread submitter([&] { ex::start(operation); });
  const auto id = submitter.get_id();
  submitter.join();

  return id;
}

template <class Predicate>
void drive_until(sf::runtime &runtime, Predicate reached) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;

  while (!reached()) {
    for (auto lane : provider_test::lanes) {
      check(runtime.drive(lane, 1) != sf::runtime_progress::wrong_agent);
    }
    check(std::chrono::steady_clock::now() < deadline);
  }
}

struct delivery {
  unsigned calls = 0;
  bool value = false;
  bool stopped = false;
  std::optional<sf::runtime_error> io_error;
  std::optional<ex::fixed_pool_error> cpu_error;
  std::thread::id agent;

  void finish() noexcept {
    check(++calls == 1);
    agent = std::this_thread::get_id();
  }
};

template <class Token = ex::never_stop_token> struct schedule_receiver {
  using receiver_concept = ex::receiver_tag;

  delivery *result;
  Token token{};

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }

  void set_value() && noexcept {
    result->value = true;
    result->finish();
  }
  void set_stopped() && noexcept {
    result->stopped = true;
    result->finish();
  }
  void set_error(sf::runtime_error error) && noexcept {
    result->io_error = error;
    result->finish();
  }
  void set_error(ex::fixed_pool_error error) && noexcept {
    result->cpu_error = error;
    result->finish();
  }
};

template <class Sch>
void retained_cpu(sf::runtime &runtime, const Sch &handle) {
  std::array<delivery, 8> records;
  std::stop_source stop;
  using Sink = schedule_receiver<std::stop_token>;
  using Op = ex::connect_result_t<decltype(ex::enqueue(handle)), Sink>;
  std::array<std::unique_ptr<Op>, 8> pending;
  execution_test::cpu_publications observed;

  std::thread submitter([&] {
    execution_test::watch_cpu_publications(&observed);

    for (std::size_t i = 0; i != pending.size(); ++i) {
      pending[i] = std::make_unique<Op>(ex::detail::emplace_operation{[&, i] {
        return ex::connect(
            ex::enqueue(handle),
            Sink{&records[i], i == 0 ? stop.get_token() : std::stop_token{}});
      }});
      ex::start(*pending[i]);
    }
    execution_test::watch_cpu_publications(nullptr);
  });
  const auto caller = submitter.get_id();
  submitter.join();

  for (const auto &record : records) {
    check(record.calls == 0);
  }
  check(observed.fabric && observed.attempts == pending.size());

  delivery busy;
  execution_test::cpu_publications rejected;
  auto contender = ex::connect(ex::enqueue(handle), schedule_receiver<>{&busy});
  {
    execution_test::cpu_gate gate(observed.fabric);
    std::thread caller([&] {
      execution_test::watch_cpu_publications(&rejected);
      ex::start(contender);
      execution_test::watch_cpu_publications(nullptr);
    });
    const auto agent = caller.get_id();
    caller.join();
    check(busy.calls == 1 && busy.agent == agent && rejected.attempts == 1 &&
          rejected.fabric == observed.fabric &&
          busy.cpu_error == ex::fixed_pool_error::busy);
  }

  delivery overflow;
  auto full = ex::connect(ex::enqueue(handle), schedule_receiver<>{&overflow});
  const auto overflow_submitter = start_from_submitter(full);
  check(overflow.calls == 1 && overflow.agent == overflow_submitter &&
        overflow.cpu_error == ex::fixed_pool_error::queue_full);

  stop.request_stop();
  delivery pre;
  auto pre_stopped =
      ex::connect(ex::enqueue(handle), Sink{&pre, stop.get_token()});
  const auto pre_submitter = start_from_submitter(pre_stopped);
  check(pre.calls == 1 && pre.stopped && pre.agent == pre_submitter);

  drive_until(runtime, [&] {
    for (auto &record : records) {
      if (record.calls == 0) {
        return false;
      }
    }

    return true;
  });

  for (std::size_t i = 0; i != records.size(); ++i) {
    check(records[i].calls == 1 && records[i].agent != caller &&
          records[i].agent == std::this_thread::get_id() &&
          (i == 0 ? records[i].stopped : records[i].value));
  }
}

void io_pipeline(sf::runtime &runtime) {
  const auto driver = std::this_thread::get_id();
  std::atomic<bool> done = false;
  std::binary_semaphore admission{0};
  std::jthread consumer([&] {
    auto io = ex::as_scheduler(runtime.io_scheduler());
    auto started = ex::starts_on(io, ex::just()) | ex::then([]() noexcept {
                     return std::this_thread::get_id();
                   });
    execution_test::watch_accepted_io_publication(&admission);
    auto result = ex::sync_wait(std::move(started));
    check(result && std::get<0>(*result) == driver);
    done.store(true, std::memory_order_release);
  });
  // This case exercises accepted delivery. The busy path has a separate gate.
  check(admission.try_acquire_for(5s));
  drive_until(runtime, [&] { return done.load(std::memory_order_acquire); });
  consumer.join();

  auto invalid = ex::as_scheduler(runtime.io_scheduler(1));

  try {
    ex::sync_wait(invalid.schedule_after(0ns));
    check(false);
  } catch (sf::runtime_error error) {
    check(error == sf::runtime_error::invalid_shard);
  }
}

void io_scheduling(sf::runtime &runtime, void *native_state) {
  std::stop_source already_stopped;
  already_stopped.request_stop();

  using Sink = schedule_receiver<std::stop_token>;
  delivery invalid;
  auto invalid_op = ex::connect(ex::enqueue(runtime.io_scheduler(1)),
                                Sink{&invalid, already_stopped.get_token()});
  const auto reject_submitter = start_from_submitter(invalid_op);
  check(invalid.calls == 1 && invalid.agent == reject_submitter &&
        invalid.io_error == sf::runtime_error::invalid_shard);

  delivery pre;
  auto pre_op = ex::connect(ex::enqueue(runtime.io_scheduler()),
                            Sink{&pre, already_stopped.get_token()});
  const auto pre_submitter = start_from_submitter(pre_op);
  check(pre.calls == 1 && pre.agent == pre_submitter && pre.stopped);

  delivery busy;
  unsigned attempts = 0;
  auto contender = ex::connect(ex::enqueue(runtime.io_scheduler()),
                               schedule_receiver<>{&busy});
  {
    execution_test::io_gate gate(native_state);
    std::thread caller([&] {
      execution_test::watch_io_publications(&attempts);
      ex::start(contender);
      execution_test::watch_io_publications(nullptr);
    });
    const auto agent = caller.get_id();
    caller.join();
    check(busy.calls == 1 && busy.agent == agent && attempts == 1 &&
          busy.io_error == sf::runtime_error::busy);
  }

  std::array<delivery, 8> records;
  std::stop_source cancel;
  using Op = ex::connect_result_t<io_source, Sink>;
  std::array<std::unique_ptr<Op>, 8> pending;
  std::thread submitter([&] {
    for (std::size_t i = 0; i != pending.size(); ++i) {
      pending[i] = std::make_unique<Op>(ex::detail::emplace_operation{[&, i] {
        return ex::connect(
            ex::enqueue(runtime.io_scheduler()),
            Sink{&records[i], i == 0 ? cancel.get_token() : std::stop_token{}});
      }});
      ex::start(*pending[i]);
    }
  });
  const auto publisher = submitter.get_id();
  submitter.join();

  delivery capacity;
  auto full = ex::connect(ex::enqueue(runtime.io_scheduler()),
                          schedule_receiver<>{&capacity});
  const auto cap_submitter = start_from_submitter(full);
  check(capacity.calls == 1 && capacity.agent == cap_submitter &&
        capacity.io_error == sf::runtime_error::capacity);

  cancel.request_stop();
  drive_until(runtime, [&] {
    for (auto &record : records) {
      if (record.calls == 0) {
        return false;
      }
    }

    return true;
  });

  for (std::size_t i = 0; i != records.size(); ++i) {
    check(records[i].agent == std::this_thread::get_id() &&
          records[i].agent != publisher &&
          (i == 0 ? records[i].stopped : records[i].value));
  }
}

// The public C++26 adapter must preserve the native timed-queue fairness and
// owner-affine value delivery, including when a future deadline crosses while
// all seven other slots remain backlogged. This is a correctness stimulus.
struct io_deadline_fixture {
  using clock = io_scheduler::clock;
  static constexpr std::size_t hot_count = 22;
  clock::time_point due;
  std::thread::id owner;
  std::array<unsigned, hot_count + 1> deliveries{};
  std::size_t served{};

  struct receiver {
    using receiver_concept = ex::receiver_tag;
    io_deadline_fixture &fixture;
    std::size_t index;

    void set_value() && noexcept { fixture.complete(index); }
    void set_error(sf::runtime_error) && noexcept { check(false); }
    void set_stopped() && noexcept { check(false); }
  };

  using sender = decltype(ex::schedule(std::declval<io_scheduler>()));
  using operation = ex::connect_result_t<sender, receiver>;
  operation *work{};

  void complete(std::size_t index) noexcept {
    const auto entered = clock::now();
    check(std::this_thread::get_id() == owner);
    check(++deliveries[index] == 1);
    ++served;
    if (index == hot_count) {
      check(entered >= due + 1ms && served > 1 && served - 1 <= 8);
    } else if (index == 0) {
      for (std::size_t hot = 1; hot <= 7; ++hot)
        ex::start(work[hot]);
      ex::start(work[hot_count]);
      check(clock::now() < due); // The stimulus must arm a future timer.
      while (clock::now() < due + 1ms)
        std::this_thread::sleep_until(due + 1ms);
    } else if (index + 7 < hot_count) {
      ex::start(work[index + 7]);
    }
  }
};

void io_future_progress(sf::runtime &runtime) {
  auto io = ex::as_scheduler(runtime.io_scheduler());
  const auto due = io_scheduler::clock::now() + 100ms;
  io_deadline_fixture fixture{due, std::this_thread::get_id()};
  auto work = [&]<std::size_t... N>(std::index_sequence<N...>) {
    return std::array{ex::connect(
        N == fixture.hot_count ? io.schedule_at(due) : ex::schedule(io),
        io_deadline_fixture::receiver{fixture, N})...};
  }(std::make_index_sequence<fixture.hot_count + 1>{});
  fixture.work = work.data();
  ex::start(work[0]);
  drive_until(runtime, [&] { return fixture.served == fixture.hot_count + 1; });

  for (auto count : fixture.deliveries)
    check(count == 1);
}

// Pin the cursor with a single kickoff. It fills the seven low slots with
// hot work and the last with a timer. The first hot receiver refills its
// slot before another thread requests stop while the owner is in delivery.
struct timer_race {
  sf::runtime &runtime;
  sf::shutdown_mode mode;
  std::stop_source stop{};
  std::binary_semaphore entered{0}, resume{0};
  std::thread::id owner = std::this_thread::get_id();
  static constexpr std::size_t timer = 9;
  std::array<unsigned, timer + 1> calls{};
  unsigned served{};

  struct receiver {
    using receiver_concept = ex::receiver_tag;
    timer_race &race;
    std::size_t index;
    stop_environment get_env() const noexcept {
      return ex::prop{ex::get_stop_token, index == timer ? race.stop.get_token()
                                                         : std::stop_token{}};
    }
    void set_value() && noexcept { race.deliver(index, false); }
    void set_stopped() && noexcept { race.deliver(index, true); }
    void set_error(sf::runtime_error) && noexcept { check(false); }
  };
  using operation = ex::connect_result_t<io_at, receiver>;
  operation *work{};

  void deliver(std::size_t index, bool stopped) noexcept {
    check(std::this_thread::get_id() == owner && ++calls[index] == 1);
    ++served;
    if (index == 0) {
      check(!stopped);
      for (std::size_t n = 1; n <= 7; ++n)
        ex::start(work[n]);
      ex::start(work[timer]);
    } else if (index == timer) {
      check(stopped && served > 2 && served - 1 <= 8);
    } else if (served == 2) {
      check(!stopped);
      ex::start(work[8]);
      entered.release();
      check(resume.try_acquire_for(5s));
    } else {
      check(stopped == (mode == sf::shutdown_mode::cancel));
    }
  }
};

void timer_stop_during_delivery(sf::runtime &runtime, sf::shutdown_mode mode) {
  timer_race race{runtime, mode};
  auto io = ex::as_scheduler(runtime.io_scheduler());
  const auto due = mode == sf::shutdown_mode::cancel
                       ? io_scheduler::clock::time_point::max()
                       : io_scheduler::clock::now();
  auto work = [&]<std::size_t... N>(std::index_sequence<N...>) {
    return std::array{
        ex::connect(N == race.timer ? io.schedule_at(due) : ex::schedule(io),
                    timer_race::receiver{race, N})...};
  }(std::make_index_sequence<timer_race::timer + 1>{});
  race.work = work.data();
  std::jthread remote([&] {
    check(race.entered.try_acquire_for(5s));
    if (mode == sf::shutdown_mode::drain)
      check(race.stop.request_stop());
    runtime.request_shutdown(mode);
    race.resume.release();
  });
  ex::start(work[0]);
  drive_until(runtime, [&] { return race.served == race.calls.size(); });
  for (auto count : race.calls)
    check(count == 1);
}

struct flow_result {
  unsigned calls = 0;
  bool stopped = false;
  std::optional<fl::flow_error> rejected;
  std::optional<sf::runtime_flow_failure_kind> failure;
  sf::runtime_flow_report report;
  std::thread::id agent;
  void *owner = nullptr;
  void (*destroy)(void *) noexcept = nullptr;

  void finish() noexcept {
    check(++calls == 1);
    agent = std::this_thread::get_id();
    if (destroy != nullptr) {
      destroy(owner);
    }
  }
};

template <class Token = ex::never_stop_token> struct flow_receiver {
  using receiver_concept = ex::receiver_tag;

  flow_result *result;
  Token token{};

  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }

  void set_value(sf::runtime_flow_report report) && noexcept {
    result->report = std::move(report);
    result->finish();
  }
  void set_error(fl::flow_error error) && noexcept {
    result->rejected = error;
    result->finish();
  }
  void set_error(sf::runtime_flow_failure error) && noexcept {
    result->failure = error.kind;
    result->report = std::move(error.report);
    result->finish();
  }
  void set_stopped() && noexcept {
    result->stopped = true;
    result->finish();
  }
};

static_assert(
    !std::invocable<ex::connect_t, runtime_source &, flow_receiver<>>);
static_assert(noexcept(ex::connect(std::declval<runtime_source>(),
                                   flow_receiver<>{})));
static_assert(!noexcept(ex::connect(std::declval<runtime_source>(),
                                    flow_receiver<std::stop_token>{})));

template <class R>
void connect_retiring(runtime_source &&source, R receiver, auto &owner) {
  using Owner = std::remove_reference_t<decltype(owner)>;
  using State = typename Owner::element_type;
  auto &result = *receiver.result;
  owner = std::make_unique<State>(ex::detail::emplace_operation{
      [&] { return ex::connect(std::move(source), std::move(receiver)); }});
  result.owner = &owner;
  result.destroy = [](void *storage) noexcept {
    static_cast<Owner *>(storage)->reset();
  };
}

void *managed_flows(sf::runtime &runtime, sf::runtime_flow_report &saved) {
  const int fd = ::memfd_create("execution flow", MFD_CLOEXEC);
  check(fd >= 0);
  auto file = sf::runtime_file::inspect(fd);
  check(file.has_value());
  constexpr fl::route control{fl::domain::control, 0, 0};
  const std::array nodes{fl::node{control, {}}};
  unsigned effects = 0;
  const std::array<sf::runtime_stage, 1> actions{sf::runtime_task_stage{
      &effects, +[](void *context, fl::node_id, const fl::stage &) noexcept {
        ++*static_cast<unsigned *>(context);

        return fl::outcome::success;
      }}};
  const sf::runtime_flow_submission_view view{{nodes, {}, {}, {}}, actions};
  auto with_file = view;
  with_file.files = std::span{&*file, 1};

  const auto offered = runtime.metrics().offers.offered;
  flow_result unused;
  {
    auto ignored = ex::connect(ex::submit_flow(runtime, with_file),
                               flow_receiver<>{&unused});
    static_cast<void>(ignored);
  }
  check(unused.calls == 0 && runtime.metrics().offers.offered == offered &&
        !runtime.metrics().managed_slot_occupied && ::fcntl(fd, F_GETFD) >= 0);

  std::stop_source pre;
  pre.request_stop();
  flow_result stopped;
  using Shared = flow_receiver<std::stop_token>;
  using SharedOp = ex::connect_result_t<runtime_source, Shared>;
  std::unique_ptr<SharedOp> stopped_op;
  connect_retiring(ex::submit_flow(runtime, with_file),
                   Shared{&stopped, pre.get_token()}, stopped_op);
  const auto stopper = start_from_submitter(*stopped_op);
  check(!stopped_op && stopped.stopped && stopped.calls == 1 &&
        stopped.agent == stopper && ::fcntl(fd, F_GETFD) >= 0 &&
        runtime.metrics().offers.offered == offered);

  flow_result rejected;
  auto malformed = with_file;
  malformed.stages = {};
  std::unique_ptr<ex::connect_result_t<runtime_source, flow_receiver<>>>
      rejected_op;
  connect_retiring(ex::submit_flow(runtime, malformed),
                   flow_receiver<>{&rejected}, rejected_op);
  const auto rejecting = start_from_submitter(*rejected_op);
  check(!rejected_op &&
        rejected.rejected == fl::flow_error::invalid_description &&
        rejected.agent == rejecting && ::fcntl(fd, F_GETFD) >= 0);

  flow_result success;
  std::unique_ptr<ex::connect_result_t<runtime_source, flow_receiver<>>>
      success_op;
  connect_retiring(ex::submit_flow(runtime, view), flow_receiver<>{&success},
                   success_op);
  const auto publisher = start_from_submitter(*success_op);
  check(success_op && effects == 0);
  drive_until(runtime, [&] { return success.calls != 0; });
  check(!success_op && success.report.nodes().size() == 1 && effects == 1 &&
        success.agent == std::this_thread::get_id() &&
        success.agent != publisher);
  saved = std::move(success.report);

  const std::array failed_actions{
      sf::runtime_stage{sf::runtime_task_stage{
          nullptr,
          +[](void *, fl::node_id, const fl::stage &) noexcept {
            return fl::outcome::failed;
          }}},
      sf::runtime_stage{sf::runtime_task_stage{
          nullptr,
          +[](void *, fl::node_id, const fl::stage &) noexcept {
            return fl::outcome::success;
          }}},
      sf::runtime_stage{sf::runtime_task_stage{
          nullptr, +[](void *, fl::node_id, const fl::stage &) noexcept {
            return fl::outcome::success;
          }}}};
  const std::array failure_nodes{nodes[0], nodes[0], nodes[0]};
  const std::array failure_edges{
      fl::edge{0, 1}, fl::edge{0, 2, fl::dependency::after_terminal}};
  const sf::runtime_flow_submission_view failing{
      {failure_nodes, failure_edges, {}, {}}, failed_actions};
  flow_result failure;
  ex::inplace_stop_source failed_stop;
  using InPlace = flow_receiver<ex::inplace_stop_token>;
  std::unique_ptr<ex::connect_result_t<runtime_source, InPlace>> failed_op;
  connect_retiring(ex::submit_flow(runtime, failing),
                   InPlace{&failure, failed_stop.get_token()}, failed_op);
  start_from_submitter(*failed_op);
  drive_until(runtime, [&] { return failure.calls != 0; });
  failed_stop.request_stop();
  check(!failed_op &&
        failure.failure == sf::runtime_flow_failure_kind::failed &&
        failure.report.nodes().size() == 3 &&
        failure.report.nodes()[0].outcome == fl::outcome::failed &&
        failure.report.nodes()[1].outcome == fl::outcome::stopped &&
        failure.report.nodes()[2].outcome == fl::outcome::success);

  std::stop_source cancel;
  flow_result cancelled;
  execution_test::stop_observation registration;
  using Custom = flow_receiver<execution_test::custom_stop_token>;
  std::unique_ptr<ex::connect_result_t<runtime_source, Custom>> cancel_op;
  connect_retiring(ex::submit_flow(runtime, with_file),
                   Custom{&cancelled, execution_test::custom_stop_token(
                                          cancel.get_token(), &registration)},
                   cancel_op);
  check(registration.registrations == 1 && registration.retirements == 0);
  start_from_submitter(*cancel_op);
  cancel.request_stop();
  drive_until(runtime, [&] { return cancelled.calls != 0; });
  check(!cancel_op && registration.retirements == 1 &&
        cancelled.failure == sf::runtime_flow_failure_kind::cancelled &&
        cancelled.agent == std::this_thread::get_id() &&
        cancelled.report.nodes().front().outcome == fl::outcome::stopped &&
        cancelled.report.file_close_errors().size() == 1 &&
        !cancelled.report.file_close_errors().front() &&
        ::fcntl(fd, F_GETFD) < 0 && effects == 1 &&
        saved.nodes().front().outcome == fl::outcome::success);

  unsigned combined = 0;
  struct join_receiver {
    using receiver_concept = ex::receiver_tag;
    unsigned *count;
    void set_value(sf::runtime_flow_report result) && noexcept {
      check(result.nodes().size() == 1);
      ++*count;
    }
    void set_error(fl::flow_error) && noexcept { std::terminate(); }
    void set_error(sf::runtime_flow_failure) && noexcept { std::terminate(); }
    void set_stopped() && noexcept { std::terminate(); }
  };
  auto joined =
      ex::connect(ex::when_all(ex::submit_flow(runtime, view), ex::just()),
                  join_receiver{&combined});
  start_from_submitter(joined);
  drive_until(runtime, [&] { return combined != 0; });
  check(combined == 1 && effects == 2);

  const std::array pipeline_nodes{nodes[0], nodes[0]};
  const std::array pipeline_edges{fl::edge{0, 1}};
  const std::array pipeline_actions{actions[0], actions[0]};
  const sf::runtime_flow_submission_view pipeline{
      {pipeline_nodes, pipeline_edges, {}, {}}, pipeline_actions};
  std::stop_source cancel_after_effect;
  flow_result partial;
  std::unique_ptr<SharedOp> partial_op;
  connect_retiring(ex::submit_flow(runtime, pipeline),
                   Shared{&partial, cancel_after_effect.get_token()},
                   partial_op);
  start_from_submitter(*partial_op);
  check(runtime.drive(sf::runtime_lane::io, 1) ==
            sf::runtime_progress::progress &&
        effects == 3 && partial.calls == 0);
  cancel_after_effect.request_stop();
  drive_until(runtime, [&] { return partial.calls != 0; });
  check(!partial_op &&
        partial.failure == sf::runtime_flow_failure_kind::cancelled &&
        partial.report.nodes().size() == 2 &&
        partial.report.nodes()[0].outcome == fl::outcome::success &&
        partial.report.nodes()[1].outcome == fl::outcome::stopped &&
        effects == 3);

  flow_result early;
  std::stop_source late_stop;
  std::unique_ptr<SharedOp> early_op;
  connect_retiring(ex::submit_flow(runtime, view),
                   Shared{&early, late_stop.get_token()}, early_op);
  submission_pause pause;
  std::atomic<bool> returned = false;
  std::thread early_publisher([&] {
    pause_after_publication = &pause;
    ex::start(*early_op);
    returned.store(true, std::memory_order_release);
  });
  check(pause.published.try_acquire_for(5s));
  drive_until(runtime, [&] { return early.calls != 0; });
  check(!early_op && !returned.load(std::memory_order_acquire) &&
        early.report.nodes().size() == 1 &&
        early.agent == std::this_thread::get_id());
  late_stop.request_stop();
  pause.resume.release();
  early_publisher.join();
  check(returned.load(std::memory_order_acquire) && early.calls == 1 &&
        effects == 4);
  return pause.state;
}

void report_lease(sf::runtime &runtime, sf::memory::unit_slot &unit,
                  std::span<std::byte> backing,
                  sf::runtime_flow_report &saved) {
  constexpr fl::route control{fl::domain::control, 0, 0};
  using sf::memory::access_mode;
  const std::array futures{sf::memory::reserve_request{&unit, backing, 64, 64}};
  const std::array accesses{fl::access{0, 0, 64, access_mode::read_write}};
  const std::array nodes{fl::node{control, accesses}};
  const std::array<sf::runtime_stage, 1> actions{sf::runtime_task_stage{
      nullptr, +[](void *, fl::node_id, const fl::stage &stage) noexcept {
        auto bytes = stage.writable_bytes(0);
        check(bytes.has_value());
        (*bytes)[0] = std::byte{0x5a};
        return fl::outcome::success;
      }}};
  flow_result produced;
  auto operation =
      ex::connect(ex::submit_flow(runtime, {{nodes, {}, {}, futures}, actions}),
                  flow_receiver<>{&produced});
  start_from_submitter(operation);
  drive_until(runtime, [&] { return produced.calls != 0; });
  check(produced.report.future().size() == 1 && produced.report.future()[0] &&
        produced.report.future()[0].bytes()[0] == std::byte{0x5a});
  saved = std::move(produced.report);

  auto transfer = saved.future()[0];
  const std::array bindings{
      fl::binding{&transfer, transfer.identity(), &transfer}};
  const std::array moving{fl::access{0, 0, 64, access_mode::read_write,
                                     fl::lease_ownership::transfer}};
  const std::array transfer_nodes{fl::node{control, moving}};
  flow_result rejected;
  auto invalid = ex::connect(
      ex::submit_flow(runtime, {{transfer_nodes, {}, bindings, {}}, {}}),
      flow_receiver<>{&rejected});
  start_from_submitter(invalid);
  check(rejected.rejected == fl::flow_error::invalid_description && transfer &&
        transfer.identity() == saved.future()[0].identity());
}

void closure(sf::runtime &runtime) {
  auto task = runtime.task_scheduler();
  auto vector = runtime.vector_scheduler();
  auto io = runtime.io_scheduler();
  delivery pending;
  auto active = ex::connect(ex::enqueue(io), schedule_receiver<>{&pending});
  start_from_submitter(active);
  check(pending.calls == 0);
  runtime.request_shutdown(sf::shutdown_mode::cancel);

  auto check_stopped = [](auto &handle) {
    delivery result;
    auto operation =
        ex::connect(ex::enqueue(handle), schedule_receiver<>{&result});
    const auto caller = start_from_submitter(operation);
    check(result.calls == 1 && result.stopped && result.agent == caller);
  };

  check_stopped(task);
  check_stopped(vector);
  check_stopped(io);
  drive_until(runtime, [&] { return pending.calls != 0; });
  check(pending.stopped && pending.agent == std::this_thread::get_id());
}

} // namespace

int main() {
  boost::ut::test("runtime execution and retained reports") = [] {
    sf::runtime_flow_report saved;
    sf::runtime_flow_report leased;
    alignas(64) std::array<std::byte, 64> backing{};
    std::optional<sf::memory::unit_slot> unit;
    provider_test::with_runtime(
        [&](sf::runtime &runtime, sf::memory::root_account &root) {
          unit.emplace(root);
          report_lease(runtime, *unit, backing, leased);
          retained_cpu(runtime, runtime.task_scheduler());
          retained_cpu(runtime, runtime.vector_scheduler());
          auto *native_state = managed_flows(runtime, saved);
          check(native_state != nullptr);
          io_pipeline(runtime);
          io_scheduling(runtime, native_state);
          io_future_progress(runtime);
          closure(runtime);
        },
        [&](sf::memory::root_account &root,
            sf::memory::reclamation_domain &reclamation) {
          check(leased.future().size() == 1 &&
                leased.future()[0].bytes()[0] == std::byte{0x5a});
          check(root.try_usage()->retained == 64);
          auto copy = leased;
          leased = {};
          check(root.try_usage()->retained == 64 && copy.future()[0]);
          copy = {};
          static_cast<void>(reclamation.reclaim());
          check(root.try_usage()->retained == 0);
          unit.reset();
        });
    boost::ut::expect(saved.nodes().size() == 1 &&
                      saved.nodes().front().outcome == fl::outcome::success);
  };

  boost::ut::test("timer cancellation during a full queue delivery") = [] {
    for (auto mode : {sf::shutdown_mode::drain, sf::shutdown_mode::cancel})
      provider_test::with_runtime([&](sf::runtime &runtime) {
        timer_stop_during_delivery(runtime, mode);
      });
  };

  return boost::ut::cfg<boost::ut::override>.run();
}
