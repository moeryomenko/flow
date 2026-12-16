#pragma once

#include <sched-flow/detail/execution/bulk.hpp>
#include <sched-flow/detail/execution/let.hpp>
#include <sched-flow/detail/execution/parallel-backend.hpp>
#include <sched-flow/detail/execution/stop-binding.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution::detail {

using parallel_scheduler_replacement::bulk_item_receiver_proxy;
using parallel_scheduler_replacement::receiver_proxy;

template <class Scheduler> struct scheduler_bulk_backend;

inline constexpr std::size_t parallel_scratch_bytes = 512;

template <class R, class Proxy,
          std::size_t ScratchBytes = parallel_scratch_bytes>
class parallel_receiver : public Proxy {
  using StopBinding =
      task_stop_binding<inplace_stop_source, stop_token_of_t<env_of_t<R>>>;

public:
  static constexpr std::size_t scratch_bytes = ScratchBytes;

  template <class Receiver>
  explicit parallel_receiver(Receiver &&receiver)
      : receiver_(std::forward<Receiver>(receiver)),
        stop_(get_stop_token(get_env(receiver_))) {}

  template <class Receiver, class Scheduler>
  parallel_receiver(Receiver &&receiver, const Scheduler &)
      : parallel_receiver(std::forward<Receiver>(receiver)) {}

  template <class Receiver, class Scheduler>
    requires requires(const Scheduler &scheduler) {
      scheduler_bulk_backend<Scheduler>::allocate_stop_source(scheduler);
    }
  parallel_receiver(Receiver &&receiver, const Scheduler &scheduler)
      : receiver_(std::forward<Receiver>(receiver)),
        stop_(get_stop_token(get_env(receiver_)), task_stop_source_factory,
              [&scheduler] {
                return scheduler_bulk_backend<Scheduler>::allocate_stop_source(
                    scheduler);
              }) {}

  void set_error(std::exception_ptr error) noexcept override {
    complete(execution::set_error, std::move(error));
  }
  void set_stopped() noexcept override { complete(execution::set_stopped); }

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

  alignas(std::max_align_t) std::array<std::byte, ScratchBytes> storage_{};

private:
  [[no_unique_address]] R receiver_;
  [[no_unique_address]] StopBinding stop_;
};

template <class... A>
using argument_packets = variant_or_empty<std::monostate, A...>;

template <class Data, class Scheduler> struct parallel_bulk_data {
  Data bulk;
  Scheduler scheduler;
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
    return unavailable_signatures{};
  }
}

template <class Data>
using parallel_bulk_scheduler =
    std::remove_cvref_t<decltype(std::declval<Data>().scheduler)>;

template <class R, class Data>
using parallel_bulk_receiver = parallel_receiver<
    R, bulk_item_receiver_proxy,
    scheduler_bulk_backend<parallel_bulk_scheduler<Data>>::scratch_bytes>;

template <bulk_form Form, class R, class Data, class Child>
class parallel_bulk_operation final : private parallel_bulk_receiver<R, Data> {
  using Base = parallel_bulk_receiver<R, Data>;
  using E = env_of_t<R>;
  using Input = predecessor_receiver<parallel_bulk_operation, E>;
  using Bulk = std::remove_cvref_t<decltype(std::declval<Data>().bulk)>;
  using Function = typename Bulk::function_type;
  using Shape = typename Bulk::shape_type;
  using Scheduler = parallel_bulk_scheduler<Data>;
  using Backend = scheduler_bulk_backend<Scheduler>;
  using Prepared = decltype(Backend::prepare(
      std::declval<const Scheduler &>(), std::size_t{},
      std::declval<bulk_item_receiver_proxy &>(), Form));
  using Policy = std::remove_cvref_t<decltype(std::declval<Bulk>().policy)>;
  using Packets = value_types_of_t<Child, forwarded_environment<E>,
                                   decayed_tuple, argument_packets>;
  static constexpr bool parallelize =
      Backend::always_partition ||
      std::same_as<Policy, std::execution::parallel_policy> ||
      std::same_as<Policy, std::execution::parallel_unsequenced_policy>;
  static constexpr bool trivial_copy =
      std::is_trivially_copyable_v<Function> &&
      std::is_trivially_copy_constructible_v<Function> &&
      std::is_trivially_constructible_v<Function, Function &>;
  struct no_copy_lock {};

  auto work_size() const noexcept -> std::optional<std::size_t> {
    const auto shape = bulk_.shape;
    if constexpr (std::numeric_limits<Shape>::digits >
                  std::numeric_limits<std::size_t>::digits) {
      if (shape > static_cast<Shape>(std::numeric_limits<std::size_t>::max()))
        return std::nullopt;
    }

    const auto size = shape > Shape{} ? static_cast<std::size_t>(shape) : 0;

    return parallelize || size == 0 ? size : std::size_t{1};
  }

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver, class D>
  parallel_bulk_operation(Child &&child, D &&data, Receiver &&receiver)
      : Base(std::forward<Receiver>(receiver), data.scheduler),
        bulk_(std::forward<D>(data).bulk),
        prepared_(Backend::prepare(data.scheduler, work_size().value_or(0),
                                   *this, Form)),
        child_(execution::connect(std::forward<Child>(child), Input{this})) {}

  parallel_bulk_operation(parallel_bulk_operation &&) = delete;
  void start() & noexcept { execution::start(child_); }

  using Base::receiver;

  template <class Channel, class... A>
  void complete(Channel channel, A &&...args) noexcept {
    if constexpr (!std::same_as<Channel, set_value_t>) {
      Base::complete(channel, std::forward<A>(args)...);
    } else {
      const auto size = work_size();
      try {
        if (!size)
          throw std::length_error("bulk shape exceeds backend index space");

        arguments_.template emplace<decayed_tuple<A...>>(
            std::forward<A>(args)...);
      } catch (...) {
        Base::set_error(std::current_exception());
        return;
      }

      Backend::template start<Form>(prepared_, *size, *this, this->storage_);
    }
  }

private:
  void execute(std::size_t begin, std::size_t end) noexcept override {
    try {
      auto callable = [&] {
        if constexpr (trivial_copy) {
          return bulk_.function;
        } else {
          const std::lock_guard lock(callable_mutex_);
          return bulk_.function;
        }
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
                        std::invoke(callable, Shape{}, Shape(bulk_.shape),
                                    args...);
                      }
                    } else if constexpr (parallelize) {
                      std::invoke(callable, static_cast<Shape>(begin), args...);
                    } else {
                      for (Shape index{}; index < bulk_.shape;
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
      const std::lock_guard lock(error_mutex_);
      if (!error_) {
        error_ = std::current_exception();
      }
    }
  }

  // The backend joins every execute before entering any terminal channel.
  void set_error(std::exception_ptr error) noexcept override {
    Base::set_error(error_ ? std::move(error_) : std::move(error));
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
                  this->Base::complete(execution::set_value,
                                       std::move(args)...);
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

  Bulk bulk_;
  Prepared prepared_;
  Packets arguments_;
  [[no_unique_address]] std::conditional_t<trivial_copy, no_copy_lock,
                                           std::mutex> callable_mutex_;
  std::mutex error_mutex_;
  std::exception_ptr error_;
  connect_result_t<Child, Input> child_;
};

template <bulk_form Form> struct parallel_bulk_tag {
  template <class Self, class... E> static consteval auto signatures() {
    using Data = std::remove_cvref_t<
        decltype(std::declval<expression_data_t<Self>>().bulk)>;

    using Scheduler = std::remove_cvref_t<
        decltype(std::declval<expression_data_t<Self>>().scheduler)>;

    return map_signatures(
        [](auto child) {
          auto answer = parallel_bulk_signatures<Form, Data>(child);
          if constexpr (valid_signatures<decltype(answer)> &&
                        scheduler_bulk_backend<Scheduler>::always_partition) {
            return owned_bulk_signatures(answer);
          } else {
            return answer;
          }
        },
        discover_signatures<expression_child_t<Self>,
                            forwarded_environment<E>...>());
  }

  template <class Self> static auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<expression_child_t<const Self &>>;

    auto placement = prop{get_completion_scheduler<set_value_t>,
                          self.template get<0>().scheduler};

    return completion_attrs<decltype(placement), bulk_value_placement<Child>>{
        {std::move(placement)}};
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

} // namespace flow::execution::detail
