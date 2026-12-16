#include <sched-flow/execution/try_schedule.hpp>
#include <atomic>

namespace ex = flow::execution;
struct lookalike {
  using receiver_concept = ex::receiver_tag;
  void set_value() && noexcept {}
  void set_error(ex::would_block_t) && noexcept {}
};
int main() {
  ex::signal_schedule_slot slot;
  auto scheduler = slot.get_scheduler();

  static_assert(ex::try_scheduler<decltype(scheduler)>);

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
