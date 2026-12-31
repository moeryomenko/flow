#pragma once

#include <flow/detail/execution/awaitable.hpp>
#include <flow/detail/execution/scheduler-bulk.hpp>

#include <concepts>
#include <memory>
#include <typeinfo>
#include <utility>

namespace flow::execution {

namespace detail {

struct task_schedule_receiver {
  using receiver_concept = receiver_tag;
  void *context;
  void (*notify)(void *, bool) noexcept;
  inplace_stop_token token;
  std::shared_ptr<inplace_stop_source> source;

  void set_value() && noexcept { notify(context, token.stop_requested()); }
};

using task_schedule_environment = prop<get_stop_token_t, inplace_stop_token>;

struct stoppable_task_schedule_receiver : task_schedule_receiver {
  auto get_env() const noexcept {
    return task_schedule_environment{get_stop_token, token};
  }

  void set_value() && noexcept { notify(context, false); }
  void set_stopped() && noexcept { notify(context, true); }
};

struct task_schedule_state {
  virtual ~task_schedule_state() = default;
  virtual void run() noexcept = 0;
};

struct task_schedule_backend {
  virtual ~task_schedule_backend() = default;
  virtual std::shared_ptr<inplace_stop_source> allocate_stop_source() const = 0;
  auto stop_factory() const noexcept {
    return [this] { return allocate_stop_source(); };
  }

  virtual std::shared_ptr<task_schedule_state>
      prepare(task_schedule_receiver) const = 0;
  virtual std::shared_ptr<task_schedule_state>
  prepare_bulk(std::size_t, bulk_item_receiver_proxy &, bulk_form) const = 0;
  virtual forward_progress_guarantee progress() const noexcept = 0;
  virtual const std::type_info &type() const noexcept = 0;
  virtual const void *scheduler() const noexcept = 0;
  virtual bool equal(const std::type_info &, const void *) const noexcept = 0;
};

template <class Sch> struct task_bulk_source {
  using sender_concept = sender_tag;
  Sch scheduler;

  struct dispatch_attributes {
    const Sch &scheduler;

    template <class... E>
    auto query(get_completion_scheduler_t<set_value_t>,
               E &&...environments) const noexcept
        -> decltype(get_completion_scheduler<set_value_t>(
            scheduler, std::forward<E>(environments)...)) {
      return get_completion_scheduler<set_value_t>(
          scheduler, std::forward<E>(environments)...);
    }

    template <class... E>
    auto query(get_completion_domain_t<set_value_t>,
               E &&...environments) const noexcept
        -> decltype(get_completion_domain<set_value_t>(
            scheduler, std::forward<E>(environments)...)) {
      return get_completion_domain<set_value_t>(
          scheduler, std::forward<E>(environments)...);
    }
  };

  // The backend uses this private sender to select the underlying bulk
  // customization. The synthetic value is started by the backend itself.
  dispatch_attributes get_env() const noexcept { return {scheduler}; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return completion_signatures<set_value_t()>{};
  }

  template <receiver R> auto connect(R &&receiver) const {
    return execution::connect(just(), std::forward<R>(receiver));
  }
};

struct task_bulk_receiver {
  using receiver_concept = receiver_tag;
  bulk_item_receiver_proxy *proxy;

  auto get_env() const noexcept {
    return prop{get_stop_token,
                proxy->template try_query<inplace_stop_token>(get_stop_token)
                    .value_or(inplace_stop_token{})};
  }

  void set_value() && noexcept { proxy->set_value(); }
  void set_error(std::exception_ptr error) && noexcept {
    proxy->set_error(std::move(error));
  }
  void set_stopped() && noexcept { proxy->set_stopped(); }
};

template <class Sch, class Alloc>
class typed_task_scheduler final : public task_schedule_backend {
  class operation final : public task_schedule_state {
    static decltype(auto) make_source(Sch &scheduler) {
      if constexpr (infallible_scheduler<Sch &, env<>>) {
        return execution::schedule(scheduler);
      } else {
        return execution::schedule(std::move(scheduler));
      }
    }
    using Source = decltype(make_source(std::declval<Sch &>()));

    static auto receiver_for(task_schedule_receiver receiver) noexcept {
      if constexpr (sender_in<Source, task_schedule_environment>) {
        using Sigs =
            completion_signatures_of_t<Source, task_schedule_environment>;
        if constexpr (std::same_as<merge_signatures<Sigs, completion_signatures<
                                                              set_value_t()>>,
                                   Sigs> &&
                      count_signatures<set_value_t, Sigs> == 1 &&
                      count_signatures<set_error_t, Sigs> == 0 &&
                      sends_stopped<Source, task_schedule_environment>) {
          return stoppable_task_schedule_receiver{std::move(receiver)};
        } else {
          return receiver;
        }
      } else {
        return receiver;
      }
    }

  public:
    operation(const Sch &scheduler, task_schedule_receiver receiver)
        : scheduler_(scheduler),
          child_(execution::connect(make_source(scheduler_),
                                    receiver_for(std::move(receiver)))) {}
    void run() noexcept override { execution::start(child_); }

  private:
    [[no_unique_address]] Sch scheduler_;
    connect_result_t<Source, decltype(receiver_for(
                                 std::declval<task_schedule_receiver>()))>
        child_;
  };

  template <bulk_form Form>
  class bulk_operation final : public task_schedule_state {
    static auto make_source(const Sch &scheduler, std::size_t size,
                            bulk_item_receiver_proxy &receiver) {
      // One chunk is a valid partition for the erased underlying scheduler.
      if constexpr (Form == bulk_form::chunked) {
        return execution::bulk(task_bulk_source<Sch>{scheduler},
                               std::execution::par, std::size_t{size != 0},
                               [&receiver, size](std::size_t) noexcept {
                                 receiver.execute(0, size);
                               });
      } else {
        return execution::bulk(task_bulk_source<Sch>{scheduler},
                               std::execution::par, size,
                               [&receiver](std::size_t index) noexcept {
                                 receiver.execute(index, index + 1);
                               });
      }
    }

    using Source =
        decltype(make_source(std::declval<const Sch &>(), std::size_t{},
                             std::declval<bulk_item_receiver_proxy &>()));

  public:
    bulk_operation(const Sch &scheduler, std::size_t size,
                   bulk_item_receiver_proxy &receiver)
        : receiver_(&receiver),
          child_(execution::connect(make_source(scheduler, size, receiver),
                                    task_bulk_receiver{&receiver})) {}

    void run() noexcept override {
      const auto token =
          receiver_->try_query<inplace_stop_token>(get_stop_token);
      if (token && token->stop_requested()) {
        receiver_->set_stopped();
        return;
      }

      execution::start(child_);
    }

  private:
    bulk_item_receiver_proxy *receiver_;
    connect_result_t<Source, task_bulk_receiver> child_;
  };

public:
  template <class S>
  typed_task_scheduler(S &&scheduler, Alloc allocator)
      : scheduler_(std::forward<S>(scheduler)),
        allocator_(std::move(allocator)) {}

  std::shared_ptr<inplace_stop_source> allocate_stop_source() const override {
    return std::allocate_shared<inplace_stop_source>(allocator_);
  }

  std::shared_ptr<task_schedule_state>
  prepare(task_schedule_receiver receiver) const override {
    return std::allocate_shared<operation>(allocator_, scheduler_,
                                           std::move(receiver));
  }
  std::shared_ptr<task_schedule_state>
  prepare_bulk(std::size_t size, bulk_item_receiver_proxy &receiver,
               bulk_form form) const override {
    if (form == bulk_form::chunked) {
      return std::allocate_shared<bulk_operation<bulk_form::chunked>>(
          allocator_, scheduler_, size, receiver);
    }

    return std::allocate_shared<bulk_operation<bulk_form::unchunked>>(
        allocator_, scheduler_, size, receiver);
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
  struct domain : default_domain {
    using default_domain::transform_sender;

    template <sender S, class E>
      requires(std::same_as<tag_of_t<S>, bulk_chunked_t> ||
               std::same_as<tag_of_t<S>, bulk_unchunked_t>) &&
              sender_in<detail::expression_child_t<S>,
                        detail::forwarded_environment<const E &>> &&
              requires(const E &environment) {
                {
                  get_completion_scheduler<set_value_t>(
                      get_env(std::declval<detail::expression_child_t<S>>()),
                      detail::forwarded_environment<const E &>{environment})
                } -> std::same_as<task_scheduler>;
              }
    static constexpr auto
    transform_sender(set_value_t, S &&source, const E &environment) noexcept(
        std::is_nothrow_constructible_v<
            std::remove_cvref_t<detail::expression_data_t<S>>,
            detail::expression_data_t<S>> &&
        std::is_nothrow_move_constructible_v<
            std::remove_cvref_t<detail::expression_data_t<S>>> &&
        std::is_nothrow_constructible_v<
            std::remove_cvref_t<detail::expression_child_t<S>>,
            detail::expression_child_t<S>>) {
      auto &&child = std::forward<S>(source).template get<1>();
      const auto attributes = [&]() -> decltype(auto) {
        if constexpr (std::same_as<std::remove_cvref_t<decltype(child)>,
                                   schedule_sender>) {
          // The completion query takes its own owner before this transform
          // forwards the child. The direct sender already owns the attributes.
          return std::as_const(child.scheduler_);
        } else {
          return get_env(child);
        }
      };
      auto scheduler = get_completion_scheduler<set_value_t>(
          attributes(), detail::forwarded_environment<const E &>{environment});
      constexpr auto form = std::same_as<tag_of_t<S>, bulk_chunked_t>
                                ? detail::bulk_form::chunked
                                : detail::bulk_form::unchunked;

      using Data = std::remove_cvref_t<detail::expression_data_t<S>>;

      return detail::make_sender<detail::parallel_bulk_tag<form>>(
          detail::parallel_bulk_data<Data, task_scheduler>{
              std::forward<S>(source).template get<0>(), std::move(scheduler)},
          std::forward<decltype(child)>(child));
    }
  };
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
  friend struct detail::scheduler_bulk_backend<task_scheduler>;
  std::shared_ptr<const detail::task_schedule_backend> backend_;
};

template <>
inline constexpr bool detail::builtin_bulk_domain<
    decltype(std::declval<const task_scheduler &>().query(
        get_completion_domain<set_value_t>))> = true;

template <class Tag>
inline constexpr bool detail::permits_completion_fallback<task_scheduler, Tag> =
    std::same_as<Tag, set_value_t>;

template <> struct detail::scheduler_bulk_backend<task_scheduler> {
  static constexpr bool always_partition = true;
  // The typed bulk state owns its storage through allocate_shared.
  static constexpr std::size_t scratch_bytes = 0;

  static std::shared_ptr<inplace_stop_source>
  allocate_stop_source(const task_scheduler &scheduler) {
    return scheduler.backend_->allocate_stop_source();
  }

  struct prepared_bulk {
    std::shared_ptr<const task_schedule_backend> scheduler;
    std::shared_ptr<task_schedule_state> operation;
  };

  static auto prepare(const task_scheduler &scheduler, std::size_t,
                      bulk_item_receiver_proxy &, bulk_form) noexcept {
    return prepared_bulk{scheduler.backend_, {}};
  }

  template <bulk_form Form>
  static void start(prepared_bulk &prepared, std::size_t size,
                    bulk_item_receiver_proxy &receiver,
                    std::span<std::byte>) noexcept {
    try {
      prepared.operation =
          prepared.scheduler->prepare_bulk(size, receiver, Form);
    } catch (...) {
      receiver.set_error(std::current_exception());
      return;
    }

    auto active = prepared.operation;
    active->run();
  }
};

class task_scheduler::schedule_sender {
  template <class R> class operation {
  public:
    using operation_state_concept = operation_state_tag;

    template <class Receiver>
    operation(std::shared_ptr<const detail::task_schedule_backend> backend,
              Receiver &&receiver)
        : receiver_(std::forward<Receiver>(receiver)),
          stop_(get_stop_token(execution::get_env(receiver_)),
                detail::task_stop_source_factory, backend->stop_factory()),
          child_(backend->prepare({this,
                                   [](void *context, bool stopped) noexcept {
                                     static_cast<operation *>(context)->deliver(
                                         stopped);
                                   },
                                   stop_.token(), stop_.retain_source()})) {}

    operation(operation &&) = delete;

    void start() & noexcept {
      auto active = child_;
      active->run();
    }

  private:
    void deliver(bool stopped) noexcept {
      stop_.detach();
      if constexpr (!unstoppable_token<stop_token_of_t<env_of_t<R>>>) {
        if (stopped) {
          execution::set_stopped(std::move(receiver_));
          return;
        }
      }

      execution::set_value(std::move(receiver_));
    }

    [[no_unique_address]] R receiver_;
    [[no_unique_address]] detail::task_stop_binding<
        inplace_stop_source, stop_token_of_t<env_of_t<R>>> stop_;
    std::shared_ptr<detail::task_schedule_state> child_;
  };

public:
  using sender_concept = sender_tag;
  explicit schedule_sender(const task_scheduler &scheduler) noexcept
      : scheduler_(scheduler) {}
  task_scheduler get_env() const noexcept { return scheduler_; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (!(detail::task_stop_environment<inplace_stop_source, E> &&
                    ...)) {
      return detail::unavailable_signatures{};
    } else if constexpr (sizeof...(E) == 0) {
      return completion_signatures<set_value_t(), set_stopped_t()>{};
    } else if constexpr ((unstoppable_token<stop_token_of_t<E>> && ...)) {
      return completion_signatures<set_value_t()>{};
    } else {
      return completion_signatures<set_value_t(), set_stopped_t()>{};
    }
  }

  template <receiver R>
    requires detail::task_stop_environment<inplace_stop_source, env_of_t<R>>
  auto connect(R &&receiver) const {
    return operation<std::remove_cvref_t<R>>(scheduler_.backend_,
                                             std::forward<R>(receiver));
  }

private:
  friend struct task_scheduler::domain;
  task_scheduler scheduler_;
};

inline auto task_scheduler::schedule() const noexcept -> schedule_sender {
  return schedule_sender(*this);
}

} // namespace flow::execution
