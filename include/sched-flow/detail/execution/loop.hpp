#pragma once

#include <sched-flow/detail/execution/protocol.hpp>
#include <sched-flow/detail/execution/wait-assist.hpp>
#include <sched-flow/detail/hosted-work.hpp>

#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <type_traits>
#include <utility>

namespace flow::execution {

struct sync_wait_t;

namespace detail {

template <class Tag> struct inline_attributes {
  template <class E>
    requires requires(const E &environment) { get_scheduler(environment); }
  constexpr decltype(auto) query(get_completion_scheduler_t<Tag>,
                                 const E &environment) const
      noexcept(noexcept(get_scheduler(environment))) {
    return get_scheduler(environment);
  }

  template <class E>
  constexpr auto query(get_completion_domain_t<Tag>,
                       const E &environment) const noexcept {
    return get_domain(environment);
  }

  constexpr forward_progress_guarantee
  query(get_forward_progress_guarantee_t) const noexcept {
    return forward_progress_guarantee::weakly_parallel;
  }
};

} // namespace detail

class inline_scheduler : public detail::inline_attributes<set_value_t> {
  template <class R> class operation {
  public:
    using operation_state_concept = operation_state_tag;

    template <class Receiver>
    constexpr explicit operation(Receiver &&receiver) noexcept(
        std::is_nothrow_constructible_v<R, Receiver>)
        : receiver_(std::forward<Receiver>(receiver)) {}

    operation(operation &&) = delete;

    constexpr void start() & noexcept { set_value(std::move(receiver_)); }

  private:
    [[no_unique_address]] R receiver_;
  };

  struct schedule_sender {
    using sender_concept = sender_tag;

    constexpr inline_scheduler get_env() const noexcept;

    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      return completion_signatures<set_value_t()>{};
    }

    template <receiver R>
    constexpr auto connect(R &&receiver) const
        noexcept(std::is_nothrow_constructible_v<std::remove_cvref_t<R>, R>) {
      return operation<std::remove_cvref_t<R>>{std::forward<R>(receiver)};
    }
  };

public:
  using scheduler_concept = scheduler_tag;

  constexpr auto schedule() const noexcept { return schedule_sender{}; }

  constexpr bool operator==(const inline_scheduler &) const noexcept {
    return true;
  }
};

template <class Tag>
inline constexpr bool
    detail::permits_completion_fallback<inline_scheduler, Tag> =
        std::same_as<Tag, set_value_t>;

constexpr inline_scheduler
inline_scheduler::schedule_sender::get_env() const noexcept {
  return {};
}

class run_loop {
  using work = ::sched_flow::native_detail::detail::hosted_work;
  using queue = ::sched_flow::native_detail::detail::hosted_queue;

  template <class R> class operation : private work {
  public:
    using operation_state_concept = operation_state_tag;

    template <class Receiver>
    explicit operation(run_loop &loop, Receiver &&receiver) noexcept(
        std::is_nothrow_constructible_v<R, Receiver>)
        : work{execute}, loop_(loop),
          receiver_(std::forward<Receiver>(receiver)) {}

    operation(operation &&) = delete;

    void start() & noexcept { loop_.push(*this); }

  private:
    static void execute(work &item) noexcept {
      auto &target = static_cast<operation &>(item).receiver_;

      using Token = stop_token_of_t<env_of_t<R>>;
      if constexpr (!unstoppable_token<Token>) {
        if (get_stop_token(get_env(target)).stop_requested()) {
          set_stopped(std::move(target));
          return;
        }
      }

      set_value(std::move(target));
    }

    run_loop &loop_;
    [[no_unique_address]] R receiver_;
  };

  struct scheduler_handle;

  struct schedule_sender {
    using sender_concept = sender_tag;
    run_loop *loop;

    constexpr scheduler_handle get_env() const noexcept;

    template <class Self, class E>
      requires requires { typename stop_token_of_t<E>; }
    static consteval auto get_completion_signatures() {
      if constexpr (unstoppable_token<stop_token_of_t<E>>) {
        return completion_signatures<set_value_t()>{};
      } else {
        return completion_signatures<set_value_t(), set_stopped_t()>{};
      }
    }

    template <receiver R>
    auto connect(R &&receiver) const
        noexcept(std::is_nothrow_constructible_v<std::remove_cvref_t<R>, R>) {
      return operation<std::remove_cvref_t<R>>{*loop,
                                               std::forward<R>(receiver)};
    }
  };

  struct scheduler_handle {
    using scheduler_concept = scheduler_tag;
    run_loop *loop;

    constexpr auto schedule() const noexcept { return schedule_sender{loop}; }

    constexpr bool
    operator==(const scheduler_handle &) const noexcept = default;

    constexpr scheduler_handle
    query(get_completion_scheduler_t<set_value_t>) const noexcept {
      return *this;
    }

    template <class... E>
      requires((requires { typename stop_token_of_t<E>; } && ...) &&
               (!unstoppable_token<stop_token_of_t<E>> && ...))
    constexpr scheduler_handle query(get_completion_scheduler_t<set_stopped_t>,
                                     E &&...) const noexcept {
      return *this;
    }

    template <class... E>
      requires(sizeof...(E) != 0 && (requires {
                 typename stop_token_of_t<E>;
               } && ...) && (!unstoppable_token<stop_token_of_t<E>> && ...))
    constexpr default_domain query(get_completion_domain_t<set_stopped_t>,
                                   E &&...) const noexcept {
      return {};
    }

    constexpr forward_progress_guarantee
    query(get_forward_progress_guarantee_t) const noexcept {
      return forward_progress_guarantee::weakly_parallel;
    }
  };

public:
  run_loop() noexcept = default;
  run_loop(run_loop &&) = delete;

  ~run_loop() {
    if (!ready_.empty() ||
        (state_ != phase::starting && state_ != phase::finished)) {
      std::terminate();
    }
  }

  auto get_scheduler() noexcept { return scheduler_handle{this}; }

  void run() noexcept { drive(nullptr); }

  void finish() noexcept {
    const std::lock_guard lock(mutex_);

    if (state_ != phase::starting && state_ != phase::running) {
      std::terminate();
    }

    state_ = phase::finishing;

    notify_driver();
  }

private:
  friend struct flow::execution::sync_wait_t;

  enum class phase { starting, running, finishing, finished };

  void drive(const detail::wait_assist *assist) noexcept {
    std::atomic<unsigned> event{0};

    std::unique_lock lock(mutex_);

    if (driver_entered_) {
      std::terminate();
    }

    driver_entered_ = true;

    if (assist != nullptr)
      assist_event_ = &event;

    if (state_ == phase::starting) {
      state_ = phase::running;
    }

    const auto ready = [this] {
      return !ready_.empty() || state_ == phase::finishing;
    };

    for (;;) {
      if (auto *next = ready_.pop()) {
        lock.unlock();

        next->execute(*next);

        lock.lock();
      } else if (state_ == phase::finishing) {
        state_ = phase::finished;
        assist_event_ = nullptr;

        return;
      }

      if (assist == nullptr) {
        changed_.wait(lock, ready);
      } else if (state_ != phase::finishing) {
        // Alternate one delegated item with one local item when both are
        // ready. A delegated callback can post to, or finish, this loop.
        // Reset only while unregistered and under the loop gate. Local
        // changes after this point set the same sticky event as publication.
        event.store(0, std::memory_order_relaxed);

        lock.unlock();

        const bool progressed = assist->help_or_arm(assist->agent, event);

        lock.lock();

        if (!progressed) {
          const bool local_ready = ready();

          lock.unlock();

          if (!local_ready)
            event.wait(0, std::memory_order_acquire);

          // The fabric gate also fences any last notification through the
          // stack pointer. Never help or execute a local item while armed.
          assist->disarm(assist->agent, event);

          lock.lock();
        }
      }
    }
  }

  void push(work &item) noexcept {
    const std::lock_guard lock(mutex_);

    if (state_ == phase::finished) {
      std::terminate();
    }

    ready_.push(item);
    notify_driver();
  }

  // Called with mutex_ held, including the notification itself.
  void notify_driver() noexcept {
    if (assist_event_ != nullptr) {
      if (!assist_event_->exchange(1, std::memory_order_release))
        assist_event_->notify_one();
    } else {
      changed_.notify_one();
    }
  }

  std::mutex mutex_;
  std::condition_variable changed_;
  queue ready_;
  phase state_ = phase::starting;
  bool driver_entered_ = false;
  std::atomic<unsigned> *assist_event_ = nullptr;
};

namespace detail {

using run_loop_scheduler = decltype(std::declval<run_loop &>().get_scheduler());

template <class Tag>
inline constexpr bool permits_completion_fallback<run_loop_scheduler, Tag> =
    std::same_as<Tag, set_value_t>;

// The no-environment stopped query is required for this scheduler. It cannot
// stand in for the query in an environment whose signature excludes stopped.
template <>
inline constexpr bool permits_query_without_arguments<
    run_loop_scheduler, get_completion_scheduler_t<set_stopped_t>> = false;

} // namespace detail

constexpr run_loop::scheduler_handle
run_loop::schedule_sender::get_env() const noexcept {
  return scheduler_handle{loop};
}

} // namespace flow::execution
