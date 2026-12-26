#include "hosted-scenarios.hpp"
#include "test-latch.hpp"
#include <flow/hosted.hpp>

#include <array>
#include <chrono>
#include <exception>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <type_traits>
#include <utility>

namespace ex = flow::native_detail;
using namespace std::chrono_literals;

namespace flow_test::hosted {
namespace {

struct receiver {
  using receiver_concept = ex::receiver_t;

  struct environment {
    flow::inplace_stop_token token;
    auto query(flow::get_stop_token_t) const noexcept { return token; }
  };

  int *result;
  flow::inplace_stop_token token{};
  void *context = nullptr;
  void (*after)(void *) noexcept = nullptr;

  environment get_env() const noexcept { return {token}; }

  void complete(int value) noexcept {
    *result = value;

    if (after != nullptr) {
      after(context);
    }
  }

  void set_value() && noexcept { complete(1); }
  void set_stopped() && noexcept { complete(-1); }
  void set_error(ex::manual_timer_error error) && noexcept {
    complete(error == ex::manual_timer_error::invalid_deadline ? -2 : -4);
  }
  void set_error(const std::exception_ptr &) && noexcept { complete(-3); }
};

struct capture_failure : std::exception {};

struct throwing_capture : receiver {
  throwing_capture() = default;
  throwing_capture(throwing_capture &&) noexcept = default;
  throwing_capture(const throwing_capture &other) : receiver(other) {
    throw capture_failure{};
  }
};

template <class Scheduler> void check_scheduler(Scheduler schedule_on) {
  static_assert(ex::scheduler<Scheduler>);

  static_assert(std::is_nothrow_copy_constructible_v<Scheduler>);

  static_assert(std::is_nothrow_swappable_v<Scheduler>);

  observe(ex::get_completion_scheduler<ex::set_value_t>(
              ex::get_env(ex::schedule(schedule_on))) == schedule_on);
}

template <class Sender, int Expected, class Drive>
void check_self_destruction(Sender offer, Drive drive,
                            flow::inplace_stop_token token = {}) {
  using operation = ex::connect_result_t<Sender, receiver>;

  static_assert(!std::is_move_constructible_v<operation>);

  alignas(operation) std::byte bytes[sizeof(operation)];

  int result = 0;
  operation *state = ::new (static_cast<void *>(bytes)) operation(ex::connect(
      offer, receiver{&result, token, static_cast<void *>(&state),
                      [](void *address) noexcept {
                        auto &operation_ptr =
                            *static_cast<operation **>(address);
                        std::destroy_at(std::exchange(operation_ptr, nullptr));
                      }}));
  ex::start(*state);
  drive();
  require(state == nullptr);
  observe_result(result, Expected);
}

} // namespace

void mutex_contenders_all_make_progress() {
  ex::detail::hosted_mutex mutex;
  constexpr std::size_t participants = 4;
  constexpr std::size_t rounds = 4096;
  std::size_t count = 0;
  test_latch attempted{participants};
  std::array<std::jthread, participants> workers;

  std::unique_lock owner(mutex);
  for (auto &worker : workers) {
    worker = std::jthread([&] {
      if (mutex.try_lock())
        std::terminate();
      attempted.count_down();

      for (std::size_t i = 0; i < rounds; ++i) {
        std::lock_guard lock(mutex);
        ++count;
      }
    });
  }
  attempted.wait();
  owner.unlock();

  for (auto &worker : workers)
    worker.join();
  observe_count(count, workers.size() * rounds);
}

void inline_completes_in_start() {
  const ex::inline_scheduler scheduler;
  check_scheduler(scheduler);
  const auto offer = ex::schedule(scheduler);

  static_assert(std::same_as<ex::completion_signatures_of_t<decltype(offer)>,
                             ex::completion_signatures<ex::set_value_t()>>);

  static_assert(ex::sender_to<decltype(offer), throwing_capture>);

  static_assert(!ex::sender_to<decltype(offer), throwing_capture &>);

  static_assert(ex::sender_to<decltype(offer), receiver &>);

  check_self_destruction<decltype(offer), 1>(offer, [] {});
}

void manual_limits_and_clock() {
  ex::manual_execution_context context;

  ex::manual_execution_context other;

  const auto scheduler = context.get_scheduler();
  check_scheduler(scheduler);
  observe(scheduler != other.get_scheduler());

  const auto epoch = context.now();

  int first = 0;

  int second = 0;

  int relative = 0;

  int absolute = 0;

  int past = 0;

  int nonpositive = 0;

  auto first_work = ex::connect(ex::schedule(scheduler), receiver{&first});
  auto second_work = ex::connect(ex::schedule(scheduler), receiver{&second});
  const auto relative_offer = scheduler.schedule_after(2ms);
  auto relative_work = ex::connect(relative_offer, receiver{&relative});
  auto absolute_work =
      ex::connect(scheduler.schedule_at(epoch + 2ms), receiver{&absolute});

  ex::start(first_work);
  ex::start(second_work);
  ex::start(absolute_work);

  const auto ran_without_budget = context.run_some(0);
  observe_count(ran_without_budget, 0);
  observe_result(first, 0);
  observe_result(second, 0);
  const auto ran_one = context.run_some(1);
  observe_count(ran_one, 1);
  observe_result(first, 1);
  observe_result(second, 0);
  const auto ran_second = context.run_one();
  observe(ran_second);
  observe_result(second, 1);
  context.run_until_idle();
  observe(context.now() == epoch);
  observe_result(absolute, 0);
  const auto moved_to_first_tick = context.advance_by(1ms);
  observe(moved_to_first_tick);

  ex::start(relative_work);

  const auto moved_to_absolute_deadline = context.advance_to(epoch + 2ms);
  observe(moved_to_absolute_deadline);

  observe_result(absolute, 0);
  observe_result(relative, 0);
  const auto ran_absolute = context.run_some(5);
  observe_count(ran_absolute, 1);
  observe_result(absolute, 1);
  observe_result(relative, 0);
  const auto moved_to_relative_deadline = context.advance_by(1ms);
  observe(moved_to_relative_deadline);

  auto past_work = ex::connect(scheduler.schedule_at(epoch), receiver{&past});
  auto nonpositive_work =
      ex::connect(scheduler.schedule_after(-1ms), receiver{&nonpositive});

  ex::start(past_work);
  ex::start(nonpositive_work);

  context.run_until_idle();

  observe_result(relative, 1);
  observe_result(past, 1);
  observe_result(nonpositive, 1);
  const auto accepted_negative_duration = context.advance_by(-1ms);
  observe(!accepted_negative_duration);
  const auto accepted_past_epoch = context.advance_to(epoch);
  observe(!accepted_past_epoch);
  observe(context.now() == epoch + 3ms);

  // Refill the drained list out of order, then append at an equal deadline.
  int early = 0, middle = 0, late = 0, equal = 0;
  auto last = ex::connect(scheduler.schedule_after(3ms), receiver{&late});
  auto head = ex::connect(scheduler.schedule_after(1ms), receiver{&early});
  auto inner = ex::connect(scheduler.schedule_after(2ms), receiver{&middle});
  auto tail = ex::connect(scheduler.schedule_after(3ms), receiver{&equal});
  ex::start(last);
  ex::start(head);
  ex::start(inner);
  ex::start(tail);

  require(context.advance_by(3ms));
  require(context.run_one());
  observe(early == 1 && middle == 0);
  require(context.run_one());
  observe(middle == 1 && late == 0);
  require(context.run_one());
  observe(late == 1 && equal == 0);
  require(context.run_one());
  observe(equal == 1);
}

void manual_closes_and_reports_overflow() {
  ex::manual_execution_context context;
  const auto scheduler = context.get_scheduler();

  const auto excessive = std::chrono::hours::max();
  const auto accepted_excessive_duration = context.advance_by(excessive);
  observe(!accepted_excessive_duration);
  check_self_destruction<decltype(scheduler.schedule_after(excessive)), -2>(
      scheduler.schedule_after(excessive), [] {});

  const auto deadline = decltype(context)::time_point::max();
  const auto moved_to_latest_deadline = context.advance_to(deadline);
  observe(moved_to_latest_deadline);
  const auto advanced_past_latest_deadline = context.advance_by(1ms);
  observe(!advanced_past_latest_deadline);
  observe(context.now() == deadline);

  check_self_destruction<decltype(scheduler.schedule_after(1ms)), -2>(
      scheduler.schedule_after(1ms), [] {});
  check_self_destruction<decltype(scheduler.schedule_at(deadline)), 1>(
      scheduler.schedule_at(deadline), [&] {
        const auto ran = context.run_one();
        observe(ran);
      });

  flow::inplace_stop_source source;

  int result = 0;
  auto pending = ex::connect(ex::schedule(scheduler),
                             receiver{&result, source.get_token()});
  ex::start(pending);

  context.finish();
  context.finish();

  const auto requested_stop = source.request_stop();
  observe(requested_stop);
  observe_result(result, 0);
  const auto delivered_stop = context.run_one();
  observe(delivered_stop);
  observe_result(result, -1);

  check_self_destruction<decltype(ex::schedule(scheduler)), -1>(
      ex::schedule(scheduler), [] {});

  const auto ran_after_close = context.run_one();
  observe(!ran_after_close);
}

void manual_limits_reentrant_work_and_drains_accepted_timers() {
  ex::manual_execution_context context;
  const auto scheduler = context.get_scheduler();
  const auto offer = ex::schedule(scheduler);

  int child_result = 0;

  int parent_result = 0;

  auto child = ex::connect(offer, receiver{&child_result});
  auto parent = ex::connect(
      offer, receiver{&parent_result, {}, &child, [](void *address) noexcept {
                        ex::start(*static_cast<decltype(child) *>(address));
                      }});
  ex::start(parent);

  const auto ran_parent = context.run_some(1);
  observe_count(ran_parent, 1);
  observe_result(parent_result, 1);
  observe_result(child_result, 0);

  int first = 0;

  int second = 0;

  const auto timer = scheduler.schedule_after(1ms);
  auto first_work = ex::connect(timer, receiver{&first});
  auto second_work = ex::connect(timer, receiver{&second});

  ex::start(first_work);
  ex::start(second_work);

  context.finish();
  context.run_until_idle();

  observe_result(child_result, 1);
  observe_result(first, 0);
  observe_result(second, 0);

  const auto reached_timer_deadline = context.advance_by(1ms);
  observe(reached_timer_deadline);
  const auto ran_first_timer = context.run_one();
  observe(ran_first_timer);
  observe_result(first, 1);
  observe_result(second, 0);
  const auto ran_second_timer = context.run_one();
  observe(ran_second_timer);
  observe_result(second, 1);
}

void loop_finishes_before_run_and_drains_reentrant_work() {
  ex::run_loop loop;

  ex::run_loop other;

  const auto scheduler = loop.get_scheduler();
  check_scheduler(scheduler);

  check_scheduler(loop.get_static_scheduler());

  observe(scheduler != other.get_scheduler());
  const auto offer = ex::schedule(scheduler);

  static_assert(
      std::same_as<ex::completion_signatures_of_t<decltype(offer)>,
                   ex::completion_signatures<
                       ex::set_value_t(), ex::set_error_t(std::exception_ptr),
                       ex::set_stopped_t()>>);

  static_assert(
      std::same_as<
          ex::completion_signatures_of_t<decltype(ex::schedule(
              loop.get_static_scheduler()))>,
          ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t()>>);

  static_assert(ex::sender_to<decltype(offer), throwing_capture &>);

  static_assert(
      !noexcept(ex::connect(offer, std::declval<throwing_capture &>())));

  static_assert(
      !ex::sender_to<decltype(ex::schedule(loop.get_static_scheduler())),
                     throwing_capture &>);

  throwing_capture capture;
  bool capture_failed = false;

  try {
    [[maybe_unused]] auto unstarted = ex::connect(offer, capture);
  } catch (const capture_failure &) {
    capture_failed = true;
  }
  observe(capture_failed);

  observe(ex::get_completion_scheduler<ex::set_stopped_t>(ex::get_env(offer)) ==
          scheduler);

  int child_result = 0;

  int running_result = 0;

  int cancelled_result = 0;

  flow::inplace_stop_source source;

  auto child = ex::connect(offer, receiver{&child_result});
  auto running = ex::connect(
      offer, receiver{&running_result, {}, &child, [](void *address) noexcept {
                        ex::start(*static_cast<decltype(child) *>(address));
                      }});
  auto cancelled =
      ex::connect(offer, receiver{&cancelled_result, source.get_token()});

  ex::start(running);
  ex::start(cancelled);

  const auto requested_stop = source.request_stop();
  observe(requested_stop);

  loop.finish();
  loop.finish();

  observe_result(running_result, 0);
  observe_result(cancelled_result, 0);
  observe_result(child_result, 0);

  loop.run();

  observe_result(running_result, 1);
  observe_result(cancelled_result, -1);
  observe_result(child_result, 1);
}

void loop_wakes_and_publishes_multiple_producers() {
  ex::run_loop loop;
  const auto offer = ex::schedule(loop.get_scheduler());

  flow_test::test_latch dispatched{1};

  int wakeup = 0;
  auto handshake = ex::connect(
      offer,
      receiver{&wakeup, {}, &dispatched, [](void *address) noexcept {
                 static_cast<flow_test::test_latch *>(address)->count_down();
               }});

  std::thread driver([&] { loop.run(); });

  ex::start(handshake);

  dispatched.wait();
  const auto observed_wakeup = wakeup;

  struct receipt {
    int result = 0;
    int published = 0;
    std::thread::id driver_id;
    int observed_publication = 0;
    bool ran_on_driver = false;
  };

  constexpr std::size_t count = 64;

  std::array<receipt, count> first{};

  std::array<receipt, count> second{};

  const auto connect_batch = [&]<std::size_t... I>(auto &receipts,
                                                   std::index_sequence<I...>) {
    const auto on_complete = [](void *address) noexcept {
      auto &work = *static_cast<receipt *>(address);
      work.observed_publication = work.published;
      work.ran_on_driver = work.driver_id == std::this_thread::get_id();
    };

    return std::array{ex::connect(
        offer,
        receiver{&receipts[I].result, {}, &receipts[I], on_complete})...};
  };
  auto first_work = connect_batch(first, std::make_index_sequence<count>{});
  auto second_work = connect_batch(second, std::make_index_sequence<count>{});

  const auto driver_id = driver.get_id();

  flow_test::test_latch producing{2};
  const auto submit = [&](auto &receipts, auto &work) {
    producing.arrive_and_wait();

    for (std::size_t index = 0; index != count; ++index) {
      receipts[index].published = 42;
      receipts[index].driver_id = driver_id;
      ex::start(work[index]);
    }
  };
  std::thread submitter([&] { submit(first, first_work); });
  submit(second, second_work);

  submitter.join();

  loop.finish();

  driver.join();

  observe_result(observed_wakeup, 1);

  for (const auto *batch : {&first, &second}) {
    for (const auto &work : *batch) {
      observe_result(work.result, 1);
      observe_result(work.observed_publication, 42);
      observe(work.ran_on_driver);
    }
  }
}

void loop_stopped_receiver_can_destroy_state() {
  ex::run_loop loop;

  flow::inplace_stop_source source;
  const auto requested_stop = source.request_stop();
  observe(requested_stop);

  const auto offer = ex::schedule(loop.get_scheduler());
  check_self_destruction<decltype(offer), -1>(
      offer,
      [&] {
        loop.finish();
        loop.run();
      },
      source.get_token());
}

void static_scheduler_receiver_can_destroy_state() {
  ex::run_loop loop;
  const auto offer = ex::schedule(loop.get_static_scheduler());
  check_self_destruction<decltype(offer), 1>(offer, [&] {
    loop.finish();
    loop.run();
  });
}
} // namespace flow_test::hosted
