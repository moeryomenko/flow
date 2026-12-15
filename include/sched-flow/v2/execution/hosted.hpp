#pragma once

#include <sched-flow/detail/execution/native-poll.hpp>

#include <exception>
#include <utility>

namespace sched_flow::v2::execution {

namespace detail {

using native_loop_handle =
    decltype(std::declval<::sched_flow::execution::run_loop &>()
                 .get_scheduler());
using native_loop_signatures =
    completion_signatures<set_value_t(), set_error_t(std::exception_ptr),
                          set_stopped_t()>;
using native_cpu_signatures = completion_signatures<
    set_value_t(), set_error_t(::sched_flow::execution::fixed_pool_error),
    set_stopped_t()>;

class hosted_loop_scheduler {
public:
  using scheduler_concept = scheduler_tag;

  explicit hosted_loop_scheduler(native_loop_handle resource) noexcept
      : resource_(resource) {}

  auto schedule() const noexcept {
    return make_native_poll_sender<native_loop_signatures>(resource_.schedule(),
                                                           *this);
  }

  bool operator==(const hosted_loop_scheduler &) const noexcept = default;

  hosted_loop_scheduler
  query(get_completion_scheduler_t<set_value_t>) const noexcept {
    return *this;
  }

  hosted_loop_scheduler
  query(get_completion_scheduler_t<set_stopped_t>) const noexcept {
    return *this;
  }

  forward_progress_guarantee
  query(get_forward_progress_guarantee_t) const noexcept {
    return forward_progress_guarantee::weakly_parallel;
  }

private:
  native_loop_handle resource_;
};

template <>
inline constexpr bool uniform_transfer_stops<hosted_loop_scheduler> = true;

} // namespace detail

inline auto as_scheduler(detail::native_loop_handle resource) noexcept {
  return detail::hosted_loop_scheduler(resource);
}

inline auto enqueue(detail::native_loop_handle resource) noexcept {
  return as_scheduler(resource).schedule();
}

inline auto enqueue(const cpu::task_scheduler &resource) noexcept {
  return detail::make_native_poll_sender<detail::native_cpu_signatures>(
      resource.schedule());
}

inline auto enqueue(const cpu::vector_scheduler &resource) noexcept {
  return detail::make_native_poll_sender<detail::native_cpu_signatures>(
      resource.schedule());
}

} // namespace sched_flow::v2::execution
