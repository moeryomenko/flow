#pragma once

#include <sched-flow/execution/hosted.hpp>
#include <sched-flow/runtime.hpp>

#include <chrono>
#include <concepts>
#include <utility>

namespace flow::execution {

namespace detail {

using runtime_io_signatures = completion_signatures<
    set_value_t(), set_error_t(::sched_flow::runtime_error), set_stopped_t()>;

class runtime_io_scheduler {
public:
  using scheduler_concept = scheduler_tag;
  using clock = ::sched_flow::io::scheduler::clock;

  explicit runtime_io_scheduler(::sched_flow::io::scheduler resource) noexcept
      : resource_(std::move(resource)) {}

  auto schedule() const noexcept {
    return make_native_poll_sender<runtime_io_signatures>(resource_.schedule(),
                                                          *this);
  }

  auto schedule_at(clock::time_point deadline) const noexcept {
    return make_native_poll_sender<runtime_io_signatures>(
        resource_.schedule_at(deadline), *this);
  }

  template <std::integral Rep, class Period>
    requires std::convertible_to<std::chrono::duration<Rep, Period>,
                                 clock::duration>
  auto schedule_after(std::chrono::duration<Rep, Period> delay) const noexcept {
    return make_native_poll_sender<runtime_io_signatures>(
        resource_.schedule_after(delay), *this);
  }

  runtime_io_scheduler
  query(get_completion_scheduler_t<set_value_t>) const noexcept {
    return *this;
  }

  bool operator==(const runtime_io_scheduler &) const noexcept = default;

  forward_progress_guarantee
  query(get_forward_progress_guarantee_t) const noexcept {
    return forward_progress_guarantee::weakly_parallel;
  }

private:
  ::sched_flow::io::scheduler resource_;
};

template <> inline constexpr bool inline_rejection<runtime_io_scheduler> = true;

} // namespace detail

inline auto as_scheduler(::sched_flow::io::scheduler resource) noexcept {
  return detail::runtime_io_scheduler{std::move(resource)};
}

inline auto enqueue(const ::sched_flow::io::scheduler &resource) noexcept {
  return detail::make_native_poll_sender<detail::runtime_io_signatures>(
      resource.schedule());
}

inline auto enqueue(const detail::runtime_io_scheduler &resource) noexcept {
  return resource.schedule();
}

inline auto
submit_flow(const ::sched_flow::runtime &resource,
            ::sched_flow::runtime_flow_submission_view submission) noexcept {
  return detail::bind_resource(resource.submit_flow(submission));
}

inline auto
transform_file(::sched_flow::runtime &resource,
               ::sched_flow::file_transform_request request) noexcept {
  return detail::bind_resource(resource.transform_file(std::move(request)));
}

inline auto when_quiescent(const ::sched_flow::runtime &resource) noexcept {
  return detail::bind_resource(resource.when_quiescent());
}

} // namespace flow::execution
