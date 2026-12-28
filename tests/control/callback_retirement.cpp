#include "callback_retirement.hpp"

#include <boost/ut.hpp>

#include <array>
#include <atomic>
#include <barrier>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <latch>
#include <memory>
#include <optional>
#include <source_location>
#include <thread>
#include <utility>

namespace {

using flow::inplace_stop_source;
using flow::inplace_stop_token;
using flow::control::admission;
using flow::control::callback_retirement_service;
using flow::control::operation_control;
using flow::control::progress;
using flow::control::stop_notification;

[[noreturn]] void fail(std::source_location where) {
  std::fprintf(stderr, "%s:%u: callback retirement check failed\n",
               where.file_name(), static_cast<unsigned>(where.line()));
  std::abort();
}

void check(bool condition,
           std::source_location where = std::source_location::current()) {
  boost::ut::expect(condition);
  if (!condition)
    fail(where);
}

template <class T>
T &require(std::optional<T> &value,
           std::source_location where = std::source_location::current()) {
  if (!value)
    fail(where);
  return *value;
}

struct callback_probe {
  std::latch entered{1};
  std::latch resume{1};
  std::latch deregistering{1};
  bool returned{};
  bool destroyed{};

  static void invoke(void *context) noexcept {
    auto &self = *static_cast<callback_probe *>(context);
    self.entered.count_down();
    self.resume.wait();
    self.returned = true;
  }
};

struct observed_token {
  template <class Fn> class callback_type {
  public:
    callback_type(observed_token token, Fn invoke)
        : after_{*token.probe}, callback_(token.token, invoke) {}

    ~callback_type() { after_.probe.deregistering.count_down(); }

  private:
    struct after_deregistration {
      callback_probe &probe;
      ~after_deregistration() { probe.destroyed = true; }
    };

    after_deregistration after_;
    flow::inplace_stop_callback<Fn> callback_;
  };

  bool stop_requested() const noexcept { return token.stop_requested(); }
  bool stop_possible() const noexcept { return token.stop_possible(); }
  bool operator==(const observed_token &) const = default;

  inplace_stop_token token;
  callback_probe *probe;
};

struct operation {
  std::shared_ptr<inplace_stop_source> source =
      std::make_shared<inplace_stop_source>();
  std::atomic<unsigned> finalizer_wakes{};
  unsigned deliveries{};
  operation_control control;

  explicit operation(unsigned capacity = 1)
      : control({this, &signal}, {this, &deliver}, capacity) {}

  static void signal(void *context, progress event) noexcept {
    auto &self = *static_cast<operation *>(context);
    if (event == progress::finalizer) {
      self.finalizer_wakes.fetch_add(1, std::memory_order_release);
      self.finalizer_wakes.notify_one();
    }
  }

  static void deliver(void *context) noexcept {
    auto &self = *static_cast<operation *>(context);
    self.source.reset();
    ++self.deliveries;
  }
};

using observed_callback = observed_token::callback_type<stop_notification>;
using service_type = callback_retirement_service<sizeof(observed_callback),
                                                 alignof(observed_callback)>;

void paused_callback(bool reject_publication) {
  callback_probe probe;
  operation f{reject_publication ? 0U : 1U};
  service_type service{1};
  auto retirement = service.try_reserve();
  require(retirement)
      .register_callback(observed_token{f.source->get_token(), &probe},
                         stop_notification{&probe, &callback_probe::invoke});

  // The stop caller independently owns the source until request_stop returns.
  bool stop_requested = false;
  std::jthread stopper([source = f.source, &stop_requested] {
    stop_requested = source->request_stop();
  });
  probe.entered.wait();
  check(!service.try_reserve());

  // Keep the management worker and its only pending slot occupied throughout
  // teardown. This pending slot and the application queue have no role in RET.
  std::latch management_busy{1};
  std::latch release_management{1};
  std::jthread management([&] {
    management_busy.count_down();
    release_management.wait();
  });
  management_busy.wait();
  operation management_queue{1};
  auto management_entry = management_queue.control.try_publish();
  check(management_entry.status() == admission::accepted);
  check(management_queue.control.try_publish().status() == admission::full);
  operation application_queue{1};
  auto queued = application_queue.control.try_publish();
  check(queued.status() == admission::accepted);
  check(application_queue.control.try_publish().status() == admission::full);

  auto publish = f.control.try_publish();
  check(publish.status() ==
        (reject_publication ? admission::full : admission::accepted));
  std::move(publish).retire();
  f.control.seal();
  auto drain = f.control.try_take_drain();
  std::move(require(retirement)).retire(std::move(require(drain)));

  // This owner continues while a separate lane is inside deregistration.
  probe.deregistering.wait();
  check(!service.try_reserve());
  check(!f.control.try_take_finalizer() && f.finalizer_wakes == 0);
  check(application_queue.control.try_publish().status() == admission::full);
  check(management_queue.control.try_publish().status() == admission::full);
  check(f.source && f.deliveries == 0);

  operation unrelated;
  unrelated.control.seal();
  auto unrelated_drain = unrelated.control.try_take_drain();
  std::move(require(unrelated_drain)).complete();
  auto unrelated_terminal = unrelated.control.try_take_finalizer();
  std::move(require(unrelated_terminal)).deliver();
  check(unrelated.deliveries == 1 && f.deliveries == 0);

  probe.resume.count_down();
  f.finalizer_wakes.wait(0, std::memory_order_acquire);
  auto terminal = f.control.try_take_finalizer();
  check(probe.returned && probe.destroyed);
  check(service.try_reserve().has_value());
  std::move(require(terminal)).deliver();
  check(f.deliveries == 1 && !f.source && !f.control.try_take_finalizer());
  release_management.count_down();
  stopper.join();
  management.join();
  check(stop_requested);
}

void immediate_stop_and_unused_capacity() {
  operation f{1};
  unsigned notifications{};
  service_type service{1};
  check(service.try_reserve().has_value()); // unused reservation returns credit
  check(f.source->request_stop());
  auto retirement = service.try_reserve();
  require(retirement)
      .register_callback(
          f.source->get_token(),
          stop_notification{&notifications, +[](void *context) noexcept {
                              ++*static_cast<unsigned *>(context);
                            }});
  check(notifications == 1);
  f.control.seal();
  auto drain = f.control.try_take_drain();
  std::move(require(retirement)).retire(std::move(require(drain)));
  f.finalizer_wakes.wait(0, std::memory_order_acquire);
  auto terminal = f.control.try_take_finalizer();
  std::move(require(terminal)).deliver();
  check(notifications == 1 && f.deliveries == 1);
}

void concurrent_retirement_of_pending_callbacks() {
  constexpr std::size_t count = 4;
  std::array<operation, count> operations;
  service_type service{count};
  std::barrier start{static_cast<std::ptrdiff_t>(count + 1)};
  std::array<std::jthread, count> owners;
  std::atomic<bool> unexpected_callback{false};

  for (std::size_t i = 0; i < count; ++i) {
    auto retirement = service.try_reserve();
    auto &f = operations[i];
    require(retirement)
        .register_callback(
            f.source->get_token(),
            stop_notification{
                &unexpected_callback, +[](void *context) noexcept {
                  static_cast<std::atomic<bool> *>(context)->store(true);
                }});
    owners[i] = std::jthread(
        [&f, &start, retirement = std::move(require(retirement))]() mutable {
          start.arrive_and_wait();
          f.control.seal();
          auto drain = f.control.try_take_drain();
          std::move(retirement).retire(std::move(require(drain)));
        });
  }
  check(!service.try_reserve());
  start.arrive_and_wait();

  for (auto &f : operations) {
    f.finalizer_wakes.wait(0, std::memory_order_acquire);
    auto terminal = f.control.try_take_finalizer();
    // Request on a formerly registered source before releasing its last owner.
    // A surviving registration would invoke the failure thunk.
    check(f.source->request_stop());
    std::move(require(terminal)).deliver();
    check(f.deliveries == 1 && f.finalizer_wakes == 1 && !f.source);
  }

  for (auto &owner : owners)
    owner.join();
  check(!unexpected_callback.load());
}

void mark_destroyed(void *context) noexcept {
  *static_cast<bool *>(context) = true;
}

void reuse_before_acknowledgement() {
  service_type::static_backing backing;
  service_type service{backing};
  callback_probe pause;
  operation next;
  bool destroyed = false;
  bool next_destroyed = false;

  struct receiver {
    service_type &service;
    std::unique_ptr<operation_control> control{};
    unsigned wakes{};
    unsigned deliveries{};
    bool successor_busy{};

    static void signal(void *context, progress event) noexcept {
      if (event == progress::finalizer)
        ++static_cast<receiver *>(context)->wakes;
    }

    static void deliver(void *context) noexcept {
      auto &self = *static_cast<receiver *>(context);
      self.control.reset();
      ++self.deliveries;
      self.successor_busy = !self.service.try_reserve();
    }
  } first{service};
  first.control = std::make_unique<operation_control>(
      operation_control::notification{&first, &receiver::signal},
      operation_control::completion{&first, &receiver::deliver});

  auto enqueue = [&](operation_control &control, bool &done) {
    auto slot = service.try_reserve();
    require(slot).register_external(&done, mark_destroyed);
    control.seal();
    auto drain = control.try_take_drain();
    std::move(require(slot)).retire(std::move(require(drain)));
  };
  enqueue(*first.control, destroyed);
  bool drove = false;
  std::jthread driver([&] {
    service_type::ack_context = &pause;
    service_type::before_ack = &callback_probe::invoke;
    drove = service.drive_one();
  });

  pause.entered.wait();
  check(destroyed && !service.has_queued_destruction());
  check(!first.control->try_take_finalizer() && first.wakes == 0);

  // The only slot now contains another generation's callback and drain.
  enqueue(next.control, next_destroyed);
  check(service.has_queued_destruction() && !service.try_reserve());
  pause.resume.count_down();
  driver.join();
  check(drove && pause.returned && first.wakes == 1);
  auto terminal = first.control->try_take_finalizer();
  std::move(require(terminal)).deliver();
  check(!first.control && first.deliveries == 1 && first.successor_busy);
  check(!next_destroyed && !next.control.try_take_finalizer() &&
        next.finalizer_wakes == 0);

  check(service.drive_one() && !service.drive_one());
  auto successor = next.control.try_take_finalizer();
  std::move(require(successor)).deliver();
  check(next_destroyed && next.finalizer_wakes == 1 && next.deliveries == 1);
  check(service.try_reserve().has_value());
}

void publication_behind_scan() {
  operation first;
  operation second;
  callback_probe probe;
  service_type service{2};
  auto earlier = service.try_reserve();
  auto later = service.try_reserve();

  bool destroyed = false;
  require(earlier).register_external(&destroyed, mark_destroyed);
  require(later).register_external(&probe, &callback_probe::invoke);

  second.control.seal();
  auto drain = second.control.try_take_drain();
  std::move(require(later)).retire(std::move(require(drain)));
  probe.entered.wait();

  // The driver passed the earlier slot and is still destroying the later one.
  first.control.seal();
  auto earlier_drain = first.control.try_take_drain();
  std::move(require(earlier)).retire(std::move(require(earlier_drain)));
  probe.resume.count_down();

  for (auto *item : {&first, &second}) {
    item->finalizer_wakes.wait(0, std::memory_order_acquire);
    auto terminal = item->control.try_take_finalizer();
    std::move(require(terminal)).deliver();
    check(item->deliveries == 1 && item->finalizer_wakes == 1);
  }
  check(destroyed && probe.returned);
}

void external_driver_notifications() {
  operation f;
  service_type::static_backing backing;
  service_type service{backing};
  auto retirement = service.try_reserve();
  std::atomic<bool> unexpected_callback{false};
  const stop_notification notify{
      &unexpected_callback, +[](void *context) noexcept {
        static_cast<std::atomic<bool> *>(context)->store(true);
      }};
  require(retirement).register_callback(f.source->get_token(), notify);

  f.control.seal();
  auto drain = f.control.try_take_drain();
  std::move(require(retirement)).retire(std::move(require(drain)));

  std::latch idle{1};
  bool drove_work = false;
  bool drove_extra = false;
  std::jthread driver([&] {
    service.wait_for_work();
    drove_work = service.drive_one();
    drove_extra = service.drive_one();
    idle.count_down();
    service.wait_for_work();
  });
  idle.wait();
  service.wake_driver();
  driver.join();
  check(drove_work);
  check(!drove_extra);

  check(f.finalizer_wakes == 1 && f.source->request_stop());
  auto terminal = f.control.try_take_finalizer();
  std::move(require(terminal)).deliver();
  check(f.deliveries == 1);
}

} // namespace

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite retirement = [] {
    "control/paused callback with accepted publication"_test = [] {
      paused_callback(false);
    };

    "control/paused callback with rejected publication"_test = [] {
      paused_callback(true);
    };

    "control/immediate stop and unused capacity"_test =
        immediate_stop_and_unused_capacity;
    "control/reuse before acknowledgement"_test = reuse_before_acknowledgement;
    "control/external driver notifications"_test =
        external_driver_notifications;
    "control/publication behind retirement scan"_test = publication_behind_scan;
    "control/concurrent retirement of pending callbacks"_test = [] {
      for (unsigned round = 0; round < 32; ++round)
        concurrent_retirement_of_pending_callbacks();
    };
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
