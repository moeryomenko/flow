#pragma once

#include <sched-flow/detail/execution26/bulk.hpp>
#include <sched-flow/detail/execution26/parallel-backend.hpp>
#include <sched-flow/detail/execution26/task.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace sched_flow::execution26 {

namespace detail {

using parallel_scheduler_replacement::bulk_item_receiver_proxy;
using parallel_scheduler_replacement::parallel_scheduler_backend;
using parallel_scheduler_replacement::receiver_proxy;

using parallel_signatures =
    completion_signatures<set_value_t(), set_error_t(std::exception_ptr),
                          set_stopped_t()>;

struct parallel_domain;
struct parallel_resource_access;

template <class R, class Proxy> class parallel_receiver : public Proxy {
public:
  template <class Receiver>
  explicit parallel_receiver(Receiver &&receiver)
      : receiver_(std::forward<Receiver>(receiver)),
        stop_(get_stop_token(get_env(receiver_))) {}

  void set_error(std::exception_ptr error) noexcept override {
    complete(execution26::set_error, std::move(error));
  }
  void set_stopped() noexcept override { complete(execution26::set_stopped); }

  const R &receiver() const noexcept { return receiver_; }

protected:
  template <class Channel, class... V>
  void complete(Channel channel, V &&...values) noexcept {
    stop_.detach();
    channel(std::move(receiver_), std::forward<V>(values)...);
  }

  std::optional<inplace_stop_token> query_stop_token() const noexcept override {
    return stop_.token();
  }

  alignas(std::max_align_t) std::array<std::byte, 512> storage_{};

private:
  [[no_unique_address]] R receiver_;
  [[no_unique_address]] task_stop_binding<inplace_stop_source,
                                          stop_token_of_t<env_of_t<R>>> stop_;
};

template <class R>
class parallel_operation : private parallel_receiver<R, receiver_proxy> {
  using Base = parallel_receiver<R, receiver_proxy>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  parallel_operation(std::shared_ptr<parallel_scheduler_backend> backend,
                     Receiver &&receiver)
      : Base(std::forward<Receiver>(receiver)), backend_(std::move(backend)) {}

  parallel_operation(parallel_operation &&) = delete;

  void start() & noexcept {
    auto active = backend_;
    active->schedule(*this, this->storage_);
  }

private:
  void set_value() noexcept override { Base::complete(execution26::set_value); }

  std::shared_ptr<parallel_scheduler_backend> backend_;
};

} // namespace detail

class parallel_scheduler {
  class schedule_sender;

public:
  using scheduler_concept = scheduler_tag;
  parallel_scheduler(const parallel_scheduler &) noexcept = default;
  parallel_scheduler &operator=(const parallel_scheduler &) noexcept = default;

  bool operator==(const parallel_scheduler &) const noexcept = default;
  schedule_sender schedule() const noexcept;

  static constexpr forward_progress_guarantee
  query(get_forward_progress_guarantee_t) noexcept {
    return forward_progress_guarantee::parallel;
  }
  parallel_scheduler query(get_completion_scheduler_t<set_value_t>,
                           auto &&...) const noexcept {
    return *this;
  }
  detail::parallel_domain query(get_domain_t) const noexcept;
  detail::parallel_domain query(get_completion_domain_t<set_value_t>,
                                auto &&...) const noexcept;

private:
  friend parallel_scheduler get_parallel_scheduler();
  friend struct detail::parallel_resource_access;
  explicit parallel_scheduler(
      std::shared_ptr<detail::parallel_scheduler_backend> backend) noexcept
      : backend_(std::move(backend)) {}

  std::shared_ptr<detail::parallel_scheduler_backend> backend_;
};

class parallel_scheduler::schedule_sender {
public:
  using sender_concept = sender_tag;
  explicit schedule_sender(const parallel_scheduler &scheduler) noexcept
      : scheduler_(scheduler) {}
  parallel_scheduler get_env() const noexcept { return scheduler_; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (!(requires { typename stop_token_of_t<E>; } && ...)) {
      throw detail::invalid_signatures{};
    }

    return detail::parallel_signatures{};
  }

  template <receiver R> auto connect(R &&receiver) const {
    return detail::parallel_operation<std::remove_cvref_t<R>>(
        scheduler_.backend_, std::forward<R>(receiver));
  }

private:
  parallel_scheduler scheduler_;
};

inline auto parallel_scheduler::schedule() const noexcept -> schedule_sender {
  return schedule_sender(*this);
}

inline parallel_scheduler get_parallel_scheduler() {
  auto backend =
      parallel_scheduler_replacement::query_parallel_scheduler_backend();
  if (!backend) {
    std::terminate();
  }

  return parallel_scheduler(std::move(backend));
}

namespace detail {

struct parallel_resource_access {
  static auto backend(const parallel_scheduler &scheduler) noexcept {
    return scheduler.backend_;
  }
};

template <class... A>
using argument_packets = variant_or_empty<std::monostate, A...>;

template <class Data> struct parallel_bulk_data {
  Data bulk;
  parallel_scheduler scheduler;
};

template <bulk_form Form, class Data, class Sig> struct parallel_signature {
  using type = completion_signatures<Sig>;
};

template <bulk_form Form, class Data, class... A>
struct parallel_signature<Form, Data, set_value_t(A...)> {};

template <bulk_form Form, class Data, class... A>
  requires decay_capture_possible<A...> &&
           bulk_invocation<Form, Data, std::decay_t<A>...>::value
struct parallel_signature<Form, Data, set_value_t(A...)> {
  using type =
      completion_signatures<set_value_t(A...), set_error_t(std::exception_ptr),
                            set_stopped_t()>;
};

template <bulk_form Form, class Data, class... Sigs>
consteval auto parallel_bulk_signatures(completion_signatures<Sigs...>) {
  if constexpr ((requires {
                  typename parallel_signature<Form, Data, Sigs>::type;
                } && ...)) {
    return merge_signatures<
        typename parallel_signature<Form, Data, Sigs>::type...>{};
  } else {
    throw invalid_signatures{};
    return completion_signatures<>{};
  }
}

template <bulk_form Form, class R, class Data, class Child>
class parallel_bulk_operation
    : private parallel_receiver<R, bulk_item_receiver_proxy> {
  using Base = parallel_receiver<R, bulk_item_receiver_proxy>;
  using E = env_of_t<R>;
  using Input = predecessor_receiver<parallel_bulk_operation, E>;
  using Bulk = std::remove_cvref_t<decltype(std::declval<Data>().bulk)>;
  using Shape = typename Bulk::shape_type;
  using Policy = std::remove_cvref_t<decltype(std::declval<Bulk>().policy)>;
  using Packets = value_types_of_t<Child, forwarded_environment<E>,
                                   decayed_tuple, argument_packets>;
  static constexpr bool parallelize =
      std::same_as<Policy, std::execution::parallel_policy> ||
      std::same_as<Policy, std::execution::parallel_unsequenced_policy>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver, class D>
  parallel_bulk_operation(Child &&child, D &&data, Receiver &&receiver)
      : Base(std::forward<Receiver>(receiver)), data_(std::forward<D>(data)),
        child_(execution26::connect(std::forward<Child>(child), Input{this})) {}

  parallel_bulk_operation(parallel_bulk_operation &&) = delete;
  void start() & noexcept { execution26::start(child_); }

  using Base::receiver;

  template <class Channel, class... A>
  void complete(Channel channel, A &&...args) noexcept {
    if constexpr (!std::same_as<Channel, set_value_t>) {
      Base::complete(channel, std::forward<A>(args)...);
    } else {
      try {
        arguments_.template emplace<decayed_tuple<A...>>(
            std::forward<A>(args)...);
      } catch (...) {
        Base::set_error(std::current_exception());
        return;
      }

      const auto shape = data_.bulk.shape;
      const auto size = shape > Shape{} ? static_cast<std::size_t>(shape) : 0;
      const auto work = parallelize || size == 0 ? size : std::size_t{1};
      auto active = parallel_resource_access::backend(data_.scheduler);
      if constexpr (Form == bulk_form::chunked) {
        active->schedule_bulk_chunked(work, *this, this->storage_);
      } else {
        active->schedule_bulk_unchunked(work, *this, this->storage_);
      }
    }
  }

private:
  void execute(std::size_t begin, std::size_t end) noexcept override {
    try {
      auto callable = [&] {
        const std::lock_guard lock(callable_mutex_);
        return data_.bulk.function;
      }();
      std::visit(
          [&](auto &packet) {
            if constexpr (!std::same_as<std::remove_cvref_t<decltype(packet)>,
                                        std::monostate>) {
              std::apply(
                  [&](auto &...args) {
                    if constexpr (Form == bulk_form::chunked) {
                      if constexpr (parallelize) {
                        std::invoke(callable, static_cast<Shape>(begin),
                                    static_cast<Shape>(end), args...);
                      } else {
                        std::invoke(callable, Shape{}, Shape(data_.bulk.shape),
                                    args...);
                      }
                    } else if constexpr (parallelize) {
                      std::invoke(callable, static_cast<Shape>(begin), args...);
                    } else {
                      for (Shape index{}; index < data_.bulk.shape;
                           index = static_cast<Shape>(index + 1)) {
                        std::invoke(callable, Shape(index), args...);
                      }
                    }
                  },
                  packet);
            }
          },
          arguments_);
    } catch (...) {
      const std::lock_guard lock(callable_mutex_);
      if (!error_) {
        error_ = std::current_exception();
      }
    }
  }

  void set_value() noexcept override {
    if (error_) {
      Base::set_error(std::move(error_));
      return;
    }

    std::visit(
        [this](auto &packet) noexcept {
          if constexpr (!std::same_as<std::remove_cvref_t<decltype(packet)>,
                                      std::monostate>) {
            std::apply(
                [this](auto &...args) noexcept {
                  Base::complete(execution26::set_value, std::move(args)...);
                },
                packet);
          }
        },
        arguments_);
  }

  void set_stopped() noexcept override {
    if (error_) {
      Base::set_error(std::move(error_));
    } else {
      Base::set_stopped();
    }
  }

  Data data_;
  Packets arguments_;
  std::mutex callable_mutex_;
  std::exception_ptr error_;
  connect_result_t<Child, Input> child_;
};

template <bulk_form Form> struct parallel_bulk_tag {
  template <class Self, class... E> static consteval auto signatures() {
    using Data = std::remove_cvref_t<
        decltype(std::declval<expression_data_t<Self>>().bulk)>;

    return parallel_bulk_signatures<Form, Data>(
        get_completion_signatures<expression_child_t<Self>,
                                  forwarded_environment<E>...>());
  }

  template <class Self> static auto get_attrs(const Self &self) noexcept {
    return prop{get_completion_scheduler<set_value_t>,
                self.template get<0>().scheduler};
  }

  template <class Self, receiver R>
  static auto connect(Self &&self, R &&receiver) {
    using Data = std::remove_cvref_t<expression_data_t<Self>>;

    return parallel_bulk_operation<Form, std::remove_cvref_t<R>, Data,
                                   expression_child_t<Self>>(
        std::forward<Self>(self).template get<1>(),
        std::forward<Self>(self).template get<0>(), std::forward<R>(receiver));
  }
};

template <class Sig> inline constexpr bool ownable_parallel_arguments = true;
template <class... A>
inline constexpr bool ownable_parallel_arguments<set_value_t(A...)> =
    ((!std::is_lvalue_reference_v<A>) && ...) && decay_capture_possible<A...>;

template <class... Sigs>
consteval bool can_own_parallel_values(completion_signatures<Sigs...>) {
  return (ownable_parallel_arguments<Sigs> && ...);
}

template <class S, class E>
concept owns_parallel_values =
    sender_in<expression_child_t<S>, forwarded_environment<const E &>> &&
    can_own_parallel_values(
        completion_signatures_of_t<expression_child_t<S>,
                                   forwarded_environment<const E &>>{});

struct parallel_domain {
  template <sender S, class E>
    requires(std::same_as<tag_of_t<S>, bulk_chunked_t> ||
             std::same_as<tag_of_t<S>, bulk_unchunked_t>) &&
            owns_parallel_values<S, E> && requires(const E &environment) {
              {
                get_completion_scheduler<set_value_t>(
                    get_env(std::declval<expression_child_t<S>>()),
                    forwarded_environment<const E &>{environment})
              } -> std::same_as<parallel_scheduler>;
            }
  static auto
  transform_sender(set_value_t, S &&source, const E &environment) noexcept(
      std::is_nothrow_constructible_v<std::remove_cvref_t<expression_data_t<S>>,
                                      expression_data_t<S>> &&
      std::is_nothrow_move_constructible_v<
          std::remove_cvref_t<expression_data_t<S>>> &&
      std::is_nothrow_constructible_v<
          std::remove_cvref_t<expression_child_t<S>>, expression_child_t<S>>) {
    auto &&child = std::forward<S>(source).template get<1>();
    auto scheduler = get_completion_scheduler<set_value_t>(
        get_env(child), forwarded_environment<const E &>{environment});
    constexpr auto form = std::same_as<tag_of_t<S>, bulk_chunked_t>
                              ? bulk_form::chunked
                              : bulk_form::unchunked;

    using Data = std::remove_cvref_t<expression_data_t<S>>;

    return make_sender<parallel_bulk_tag<form>>(
        parallel_bulk_data<Data>{std::forward<S>(source).template get<0>(),
                                 std::move(scheduler)},
        std::forward<decltype(child)>(child));
  }
};

} // namespace detail

inline detail::parallel_domain
parallel_scheduler::query(get_domain_t) const noexcept {
  return {};
}
inline detail::parallel_domain
parallel_scheduler::query(get_completion_domain_t<set_value_t>,
                          auto &&...) const noexcept {
  return {};
}

} // namespace sched_flow::execution26
