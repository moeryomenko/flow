#include <sched-flow/execution/hosted.hpp>
#include <sched-flow/execution/memory.hpp>
#include <stop_token>
#include <sched-flow/execution/extensions.hpp>
#include <tuple>

namespace ex = flow::execution;

template <class Tag, class Q, class... E>
constexpr bool no_completion_placement = !requires(const Q &q, const E &...e) {
  ex::get_completion_scheduler<Tag>(q, e...);
} && !requires(const Q &q, const E &...e) {
  ex::get_completion_domain<Tag>(q, e...);
};

template <class Q, class... E>
constexpr bool erased_placement =
    no_completion_placement<ex::set_value_t, Q, E...> &&
    no_completion_placement<ex::set_error_t, Q, E...> &&
    no_completion_placement<ex::set_stopped_t, Q, E...> &&
    no_completion_placement<void, Q, E...>;

using Manual = ex::manual_execution_context;

struct borrowed_timer {
  using scheduler_concept = ex::scheduler_tag;
  decltype(std::declval<Manual &>().get_scheduler()) scheduler;

  auto schedule() const noexcept {
    return scheduler.schedule_after(Manual::duration{1});
  }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::get_forward_progress_guarantee(scheduler);
  }
  bool operator==(const borrowed_timer &) const noexcept = default;
};

struct timer_receiver {
  using receiver_concept = ex::receiver_tag;
  int *channel;

  void set_value() && noexcept { *channel = 1; }
  void set_stopped() && noexcept { *channel = 2; }
  void set_error(ex::manual_timer_error) && noexcept { *channel = 3; }
};

bool erased_scheduler_placement() {
  using Stop = ex::prop<ex::get_stop_token_t, std::stop_token>;

  using Never = ex::prop<ex::get_stop_token_t, ex::never_stop_token>;

  using Inline = ex::any_scheduler<>;

  using InlineAttrs = ex::env_of_t<ex::schedule_result_t<Inline>>;

  static_assert(erased_placement<Inline>);

  static_assert(erased_placement<InlineAttrs>);

  static_assert(erased_placement<Inline, ex::env<>>);

  static_assert(erased_placement<InlineAttrs, ex::env<>>);

  static_assert(erased_placement<Inline &, Never>);

  static_assert(erased_placement<const InlineAttrs &, Never>);

  static_assert(erased_placement<Inline, Stop, Never>);

  static_assert(erased_placement<InlineAttrs, Stop, Never>);

  ex::inline_scheduler inline_source;

  Inline borrowed_inline(inline_source);

  auto current_inline = ex::prop{ex::get_scheduler, borrowed_inline};
  if (ex::get_scheduler(current_inline) != borrowed_inline ||
      !ex::sync_wait(ex::schedule(ex::get_scheduler(current_inline)))) {
    return false;
  }

  using Timer = ex::any_scheduler<
      ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t(),
                                ex::set_error_t(ex::manual_timer_error)>>;

  using Sender = ex::schedule_result_t<Timer>;

  using Attrs = ex::env_of_t<Sender>;

  static_assert(ex::sender_in<Sender, ex::env<>>);

  static_assert(erased_placement<Timer, ex::env<>, Stop>);

  static_assert(erased_placement<Attrs, ex::env<>, Stop>);

  static_assert(erased_placement<Timer, Stop>);

  static_assert(erased_placement<Attrs, Stop>);

  Manual first;

  Manual second;

  borrowed_timer first_timer{first.get_scheduler()};

  borrowed_timer second_timer{second.get_scheduler()};

  const Timer a(first_timer);

  const Timer b(second_timer);
  if (a == b || ex::get_scheduler(ex::prop{ex::get_scheduler, a}) != a ||
      ex::get_scheduler(ex::prop{ex::get_scheduler, b}) != b ||
      !first.advance_to(Manual::time_point::max())) {
    return false;
  }

  int overflow = 0;
  auto error = ex::connect(ex::schedule(a), timer_receiver{&overflow});
  ex::start(error);

  second.finish();

  int closed = 0;
  auto rejected = ex::connect(ex::schedule(b), timer_receiver{&closed});
  ex::start(rejected);

  return overflow == 3 && closed == 2;
}

bool environment_test() {
  std::stop_source stop;

  auto resource = std::make_shared<sched_flow::memory::system_resource>();

  ex::run_loop loop;
  auto selected = ex::schedule_with_resource(loop.get_scheduler(), resource);

  using Selected = decltype(selected);

  using Attrs = ex::env_of_t<Selected>;

  using Combined =
      decltype(ex::with_memory_resource(ex::get_env(selected), resource));

  static_assert(ex::sender_in<Selected, ex::env<>>);

  static_assert(!ex::sends_stopped<Selected, ex::env<>>);

  static_assert(no_completion_placement<ex::set_stopped_t, Attrs, ex::env<>>);

  static_assert(
      no_completion_placement<ex::set_stopped_t, Combined, ex::env<>>);

  if (ex::get_completion_scheduler<ex::set_stopped_t>(ex::get_env(selected)) !=
      loop.get_scheduler()) {
    return false;
  }

  ex::run_loop other;

  auto projected =
      ex::write_env(ex::continues_on(ex::just(), ex::inline_scheduler{}),
                    ex::prop{ex::get_scheduler, loop.get_scheduler()});
  auto joined = ex::with_memory_resource(ex::get_env(projected), resource);

  auto outer = ex::prop{ex::get_scheduler, other.get_scheduler()};
  if (ex::get_completion_scheduler<ex::set_value_t>(joined, outer) !=
      loop.get_scheduler()) {
    return false;
  }

  auto overlay = ex::with_memory_resource(
      ex::prop{ex::get_stop_token, stop.get_token()}, resource);
  auto work = ex::finally(ex::read_env(ex::get_allocator), ex::just()) |
              ex::write_env(overlay);

  auto allocator = ex::sync_wait(std::move(work));

  auto token =
      ex::sync_wait(ex::finally(ex::read_env(ex::get_stop_token), ex::just()) |
                    ex::write_env(overlay));
  if (!allocator || std::get<0>(*allocator).handle() != resource || !token ||
      std::get<0>(*token) != stop.get_token())
    return false;

  ex::bounded_queue<int> queue(1);

  stop.request_stop();

  auto stopped = ex::sync_wait(queue.async_pop() | ex::write_env(overlay));
  queue.close();

  return !stopped;
}
struct timer_sink {
  using receiver_concept = ex::receiver_tag;
  int *count;
  void set_value(auto &&...) && noexcept { ++*count; }
  void set_error(auto &&) && noexcept { *count = -1; }
  void set_stopped() && noexcept { *count = -2; }
};
bool timer_test() {
  using namespace std::chrono_literals;

  ex::manual_execution_context context;
  auto scheduler = context.get_scheduler();

  int count = 0;
  auto op = ex::connect(ex::schedule_after(scheduler, 1ms), timer_sink{&count});
  auto at = ex::connect(ex::schedule_at(scheduler, context.now() + 2ms),
                        timer_sink{&count});

  ex::start(op);
  ex::start(at);

  if (context.run_one() || !context.advance_by(1ms) || !context.run_one() ||
      count != 1)
    return false;
  if (!context.advance_by(1ms) || !context.run_one() || count != 2)
    return false;

  auto raced = ex::connect(ex::timeout_after(ex::just(2), scheduler, 1ms),
                           timer_sink{&count});
  ex::start(raced);

  if (!context.advance_by(1ms))
    return false;

  context.run_until_idle();

  return count == 3;
}
struct sink {
  using receiver_concept = ex::receiver_tag;
  int *out;
  void set_value(int n) && noexcept { *out = n; }
};

bool storage_test() {
  using S = decltype(ex::just(1));

  constexpr auto req = ex::static_connection_requirements<S, sink>().value();

  alignas(req.alignment) std::byte bytes[req.bytes];

  ex::static_operation_storage storage{bytes};

  int value = 0;

  auto prepared =
      ex::try_prepare_static_connection(storage, ex::just(23), sink{&value});
  if (!prepared || storage.idle())
    return false;

  auto busy =
      ex::try_prepare_static_connection(storage, ex::just(33), sink{&value});
  if (busy || busy.error() != ex::static_storage_error::busy)
    return false;

  ex::start(*prepared);
  prepared->reset();

  if (value != 23 || !storage.idle())
    return false;

  sink receiver{&value};

  using channels = ex::completion_signatures<ex::set_value_t(int)>;

  auto direct = ex::connect(ex::just(8), ex::any_receiver<channels>{receiver});
  ex::start(direct);

  if (value != 8)
    return false;

  ex::inline_scheduler inline_resource;

  ex::any_scheduler<> borrowed(inline_resource);
  if (!ex::sync_wait(ex::schedule(borrowed)))
    return false;

  constexpr auto layout = ex::static_split_requirements<S>().value();

  alignas(layout.alignment) std::byte split_bytes[layout.bytes];

  ex::static_operation_storage split_storage{split_bytes};
  {
    auto replay = ex::try_prepare_static_split(split_storage, ex::just(18));
    if (!replay || std::get<0>(ex::sync_wait(*replay).value()) != 18 ||
        std::get<0>(ex::sync_wait(*replay).value()) != 18)
      return false;
  }

  if (!split_storage.idle())
    return false;

  using erased =
      ex::any_sender<ex::completion_signatures<ex::set_value_t(int)>>;

  erased source{ex::just(9)};

  alignas(std::max_align_t) std::byte slot[512];

  if (source.connect_checked({}, sink{&value}).error() !=
      ex::erased_storage_error::short_backing)
    return false;

  auto op = source.connect_checked(slot, sink{&value});
  if (!op)
    return false;

  ex::start(*op);

  return value == 9 &&
         std::get<0>(ex::sync_wait(erased{ex::just(10)}).value()) == 10;
}
int main() {
  if (!erased_scheduler_placement())
    return 40;

  if (!environment_test())
    return 10;

  if (!timer_test())
    return 9;

  if (!storage_test())
    return 8;

  ex::bounded_queue<int> queue(1);
  auto pushed = ex::sync_wait(queue.async_push(42));

  int cleaned = 0;
  auto result = ex::sync_wait(ex::finally(
      queue.async_pop(), ex::just() | ex::then([&]() noexcept { ++cleaned; })));
  queue.close();

  auto shared = ex::split(ex::just(7));
  if (std::get<0>(ex::sync_wait(shared).value()) != 7 ||
      std::get<0>(ex::sync_wait(shared).value()) != 7)
    return 2;

  int iterations = 0;
  if (!ex::sync_wait(ex::repeat_n(
          [&] {
            return ex::then(ex::just(), [&]() noexcept { ++iterations; });
          },
          3)) ||
      iterations != 3)
    return 3;

  auto handed = ex::sync_wait(
      ex::deliver_on_preserving(ex::just(11), ex::inline_scheduler{}) |
      ex::upon_error([](auto &&) noexcept { return -1; }));
  if (!handed || std::get<0>(*handed) != 11)
    return 4;

  auto winner =
      ex::sync_wait_with_variant(ex::when_any(ex::just(5), ex::just(6)));
  if (!winner)
    return 5;

  int released = 0;
  auto use = ex::with_resource(
      ex::just(42), [](int &value) noexcept { return ex::just_error(value); },
      [&](int &value) noexcept {
        released = value;
        return ex::just();
      });
  try {
    ex::sync_wait(ex::upon_error(std::move(use), [](int) noexcept {}));
  } catch (...) {
    return 6;
  }

  if (released != 42)
    return 7;

  return pushed && result && std::get<0>(*result) == 42 && cleaned == 1 ? 0 : 1;
}
