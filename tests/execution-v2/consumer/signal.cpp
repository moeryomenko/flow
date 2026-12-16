#include <sched-flow/execution/try_schedule.hpp>
#include <atomic>

namespace ex = flow::execution;

template <class Q, class... E>
concept signal_placement = requires(const Q &q, const E &...e) {
  {
    ex::get_completion_scheduler<ex::set_value_t>(q, e...)
  } noexcept -> std::same_as<ex::signal_scheduler>;
  requires(
      !requires { ex::get_completion_scheduler<ex::set_error_t>(q, e...); });
  requires(
      !requires { ex::get_completion_scheduler<ex::set_stopped_t>(q, e...); });
  requires(!requires { ex::get_completion_domain<ex::set_error_t>(q, e...); });
  requires(
      !requires { ex::get_completion_domain<ex::set_stopped_t>(q, e...); });
};

struct lookalike {
  using receiver_concept = ex::receiver_tag;
  void set_value() && noexcept {}
  void set_error(ex::would_block_t) && noexcept {}
};
int main() {
  ex::signal_schedule_slot slot;
  auto scheduler = slot.get_scheduler();

  static_assert(ex::try_scheduler<decltype(scheduler)>);

  using Scheduled = decltype(ex::schedule(scheduler));

  using Bounded = decltype(ex::try_schedule(scheduler));

  using Stop = ex::prop<ex::get_stop_token_t, ex::inplace_stop_token>;

  using Never = ex::prop<ex::get_stop_token_t, ex::never_stop_token>;

  using Attrs = ex::env_of_t<Scheduled>;

  static_assert(ex::sender_in<Scheduled, ex::env<>>);

  static_assert(ex::sender_in<Bounded, ex::env<>>);

  static_assert(std::same_as<ex::error_types_of_t<Bounded, ex::env<>>,
                             std::variant<ex::would_block_t>>);

  static_assert(signal_placement<decltype(scheduler)>);

  static_assert(signal_placement<Attrs, ex::env<>>);

  static_assert(signal_placement<Attrs &, Stop>);

  static_assert(signal_placement<const Attrs &, Never>);

  static_assert(signal_placement<decltype(scheduler), ex::env<>, Stop>);

  static_assert(signal_placement<ex::env_of_t<Scheduled>, ex::env<>, Stop>);

  static_assert(signal_placement<ex::env_of_t<Bounded>, ex::env<>, Stop>);

  if (ex::get_completion_scheduler<ex::set_value_t>(
          ex::get_env(ex::schedule(scheduler)), ex::env<>{}) != scheduler) {
    return 3;
  }

  static_assert(
      !std::invocable<decltype(ex::connect),
                      decltype(ex::try_schedule(scheduler)), lookalike>);

  using result = ex::signal_schedule_result;

  auto attempt = [&] {
    std::atomic<result> record{result::pending};
    auto op = ex::connect(ex::try_schedule(scheduler),
                          ex::signal_schedule_receiver(record));
    ex::start(op);

    return record.load(std::memory_order_acquire);
  };
  if (attempt() != result::value || attempt() != result::would_block)
    return 1;

  slot.rearm();

  return attempt() == result::value ? 0 : 2;
}
