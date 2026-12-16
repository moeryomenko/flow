#pragma once

#include <sched-flow/execution.hpp>
#include <sched-flow/try_schedule.hpp>

#include <atomic>
#include <concepts>
#include <type_traits>
#include <utility>

namespace flow::execution {

using detail::native::signal_schedule_result;
using detail::native::would_block_t;

struct try_scheduler_tag {};

struct try_schedule_t {
  template <class S>
    requires requires(S &&scheduler) {
      { std::forward<S>(scheduler).try_schedule() } -> sender;
    }
  constexpr auto operator()(S &&scheduler) const
      noexcept(noexcept(std::forward<S>(scheduler).try_schedule())) {
    return std::forward<S>(scheduler).try_schedule();
  }
};
inline constexpr try_schedule_t try_schedule{};

template <class S>
concept try_scheduler =
    scheduler<S> &&
    std::derived_from<typename std::remove_cvref_t<S>::try_scheduler_concept,
                      try_scheduler_tag> &&
    requires(S &&scheduler) {
      {
        get_completion_scheduler<set_value_t>(
            get_env(try_schedule(std::forward<S>(scheduler))))
      } -> std::same_as<std::remove_cvref_t<S>>;
    };

class signal_schedule_receiver {
  detail::native::signal_schedule_receiver receiver_;
  friend class signal_scheduler;

public:
  using receiver_concept = receiver_tag;
  explicit signal_schedule_receiver(
      std::atomic<signal_schedule_result> &result) noexcept
      : receiver_(result) {}
  void set_value() && noexcept { std::move(receiver_).set_value(); }
  void set_error(would_block_t error) && noexcept {
    std::move(receiver_).set_error(error);
  }
};

class signal_scheduler {
  detail::native::signal_scheduler scheduler_;
  friend class signal_schedule_slot;
  explicit signal_scheduler(detail::native::signal_scheduler scheduler) noexcept
      : scheduler_(scheduler) {}

  template <bool Bounded> class source {
    using Native = detail::native::detail::signal_schedule_sender<Bounded>;
    Native source_;

    class operation {
      detail::native::detail::signal_schedule_operation operation_;

    public:
      using operation_state_concept = operation_state_tag;
      operation(const Native &source,
                signal_schedule_receiver receiver) noexcept
          : operation_(source.connect(std::move(receiver.receiver_))) {}
      void start() & noexcept { operation_.start(); }
    };

  public:
    using sender_concept = sender_tag;
    explicit source(Native native) noexcept : source_(native) {}
    auto get_env() const noexcept {
      return signal_scheduler(source_.get_env().scheduler);
    }

    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      if constexpr (Bounded)
        return completion_signatures<set_value_t(),
                                     set_error_t(would_block_t)>{};
      else
        return completion_signatures<set_value_t()>{};
    }

    template <class R>
      requires std::same_as<std::remove_cvref_t<R>, signal_schedule_receiver>
    auto connect(R &&receiver) const noexcept {
      return operation(source_, std::forward<R>(receiver));
    }
  };

public:
  using scheduler_concept = scheduler_tag;
  using try_scheduler_concept = try_scheduler_tag;
  bool operator==(const signal_scheduler &) const noexcept = default;
  auto schedule() const noexcept {
    return source<false>(scheduler_.schedule());
  }
  auto try_schedule() const noexcept {
    return source<true>(scheduler_.try_schedule());
  }
  auto query(get_completion_scheduler_t<set_value_t>) const noexcept {
    return *this;
  }
  auto query(get_forward_progress_guarantee_t) const noexcept {
    return forward_progress_guarantee::weakly_parallel;
  }
};

template <class Tag>
inline constexpr bool
    detail::permits_completion_fallback<signal_scheduler, Tag> =
        std::same_as<Tag, set_value_t>;

class signal_schedule_slot {
  detail::native::signal_schedule_slot slot_;

public:
  signal_scheduler get_scheduler() noexcept {
    return signal_scheduler(slot_.get_scheduler());
  }
  void rearm() noexcept { slot_.rearm(); }
};

} // namespace flow::execution
