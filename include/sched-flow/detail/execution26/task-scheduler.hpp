#pragma once

#include <sched-flow/detail/execution26/awaitable.hpp>

#include <concepts>
#include <memory>
#include <typeinfo>
#include <utility>

namespace sched_flow::execution26 {

namespace detail {

struct task_schedule_receiver {
  using receiver_concept = receiver_tag;
  void *context;
  void (*notify)(void *) noexcept;

  void set_value() && noexcept { notify(context); }
};

struct task_schedule_state {
  virtual ~task_schedule_state() = default;
  virtual void run() noexcept = 0;
};

struct task_schedule_backend {
  virtual ~task_schedule_backend() = default;
  virtual std::shared_ptr<task_schedule_state>
      prepare(task_schedule_receiver) const = 0;
  virtual forward_progress_guarantee progress() const noexcept = 0;
  virtual const std::type_info &type() const noexcept = 0;
  virtual const void *scheduler() const noexcept = 0;
  virtual bool equal(const std::type_info &, const void *) const noexcept = 0;
};

template <class Sch, class Alloc>
class typed_task_scheduler final : public task_schedule_backend {
  class operation final : public task_schedule_state {
    static decltype(auto) make_source(Sch &scheduler) {
      if constexpr (infallible_scheduler<Sch &, env<>>) {
        return execution26::schedule(scheduler);
      } else {
        return execution26::schedule(std::move(scheduler));
      }
    }
    using Source = decltype(make_source(std::declval<Sch &>()));

  public:
    operation(const Sch &scheduler, task_schedule_receiver receiver)
        : scheduler_(scheduler),
          child_(execution26::connect(make_source(scheduler_), receiver)) {}
    void run() noexcept override { execution26::start(child_); }

  private:
    [[no_unique_address]] Sch scheduler_;
    connect_result_t<Source, task_schedule_receiver> child_;
  };

public:
  template <class S>
  typed_task_scheduler(S &&scheduler, Alloc allocator)
      : scheduler_(std::forward<S>(scheduler)),
        allocator_(std::move(allocator)) {}

  std::shared_ptr<task_schedule_state>
  prepare(task_schedule_receiver receiver) const override {
    return std::allocate_shared<operation>(allocator_, scheduler_, receiver);
  }
  forward_progress_guarantee progress() const noexcept override {
    return scheduler_.query(get_forward_progress_guarantee);
  }
  const std::type_info &type() const noexcept override { return typeid(Sch); }
  const void *scheduler() const noexcept override {
    return std::addressof(scheduler_);
  }
  bool equal(const std::type_info &candidate,
             const void *pointer) const noexcept override {
    return candidate == typeid(Sch) &&
           scheduler_ == *static_cast<const Sch *>(pointer);
  }

private:
  [[no_unique_address]] Sch scheduler_;
  [[no_unique_address]] Alloc allocator_;
};

} // namespace detail

class task_scheduler {
  struct domain : default_domain {};
  class schedule_sender;

public:
  using scheduler_concept = scheduler_tag;

  template <class Sch, class Allocator = std::allocator<void>>
    requires(!std::same_as<task_scheduler, std::remove_cvref_t<Sch>>) &&
            detail::infallible_scheduler<Sch, env<>>
  explicit task_scheduler(Sch &&scheduler, Allocator allocator = {})
      : backend_(std::allocate_shared<detail::typed_task_scheduler<
                     std::remove_cvref_t<Sch>, Allocator>>(
            allocator, std::forward<Sch>(scheduler), allocator)) {}

  task_scheduler(const task_scheduler &) noexcept = default;
  task_scheduler &operator=(const task_scheduler &) noexcept = default;

  schedule_sender schedule() const noexcept;

  bool operator==(const task_scheduler &other) const noexcept {
    return backend_ == other.backend_ ||
           backend_->equal(other.backend_->type(), other.backend_->scheduler());
  }

  template <class Sch>
    requires(!std::same_as<task_scheduler, Sch>) && scheduler<Sch>
  bool operator==(const Sch &other) const noexcept {
    return backend_->equal(typeid(Sch), std::addressof(other));
  }

  forward_progress_guarantee
  query(get_forward_progress_guarantee_t) const noexcept {
    return backend_->progress();
  }
  task_scheduler query(get_completion_scheduler_t<set_value_t>,
                       auto &&...) const noexcept {
    return *this;
  }
  domain query(get_completion_domain_t<set_value_t>,
               auto &&...) const noexcept {
    return {};
  }

private:
  std::shared_ptr<const detail::task_schedule_backend> backend_;
};

class task_scheduler::schedule_sender {
  template <class R> class operation {
  public:
    using operation_state_concept = operation_state_tag;

    template <class Receiver>
    operation(std::shared_ptr<const detail::task_schedule_backend> backend,
              Receiver &&receiver)
        : receiver_(std::forward<Receiver>(receiver)),
          backend_(std::move(backend)),
          child_(
              backend_->prepare({this, [](void *context) noexcept {
                                   static_cast<operation *>(context)->deliver();
                                 }})) {}

    operation(operation &&) = delete;

    void start() & noexcept { child_->run(); }

  private:
    void deliver() noexcept {
      if constexpr (!unstoppable_token<stop_token_of_t<env_of_t<R>>>) {
        if (get_stop_token(execution26::get_env(receiver_)).stop_requested()) {
          execution26::set_stopped(std::move(receiver_));
          return;
        }
      }

      execution26::set_value(std::move(receiver_));
    }

    [[no_unique_address]] R receiver_;
    std::shared_ptr<const detail::task_schedule_backend> backend_;
    std::shared_ptr<detail::task_schedule_state> child_;
  };

public:
  using sender_concept = sender_tag;
  explicit schedule_sender(const task_scheduler &scheduler) noexcept
      : scheduler_(scheduler) {}
  task_scheduler get_env() const noexcept { return scheduler_; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (sizeof...(E) == 0) {
      return completion_signatures<set_value_t(), set_stopped_t()>{};
    } else if constexpr ((unstoppable_token<stop_token_of_t<E>> && ...)) {
      return completion_signatures<set_value_t()>{};
    } else {
      return completion_signatures<set_value_t(), set_stopped_t()>{};
    }
  }

  template <receiver R> auto connect(R &&receiver) const {
    return operation<std::remove_cvref_t<R>>(scheduler_.backend_,
                                             std::forward<R>(receiver));
  }

private:
  task_scheduler scheduler_;
};

inline auto task_scheduler::schedule() const noexcept -> schedule_sender {
  return schedule_sender(*this);
}

} // namespace sched_flow::execution26
