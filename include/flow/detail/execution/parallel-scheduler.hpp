#pragma once

#include <flow/detail/execution/scheduler-bulk.hpp>

#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>

namespace flow::execution {

namespace detail {

using parallel_scheduler_replacement::bulk_item_receiver_proxy;
using parallel_scheduler_replacement::parallel_scheduler_backend;
using parallel_scheduler_replacement::receiver_proxy;

using parallel_signatures =
    completion_signatures<set_value_t(), set_error_t(std::exception_ptr),
                          set_stopped_t()>;

struct parallel_domain;
struct parallel_resource_access;

template <class R>
class parallel_operation final : private parallel_receiver<R, receiver_proxy> {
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
  void set_value() noexcept override { Base::complete(execution::set_value); }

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

// Both the default pool and replacement backends may complete a rejected
// or stopped schedule on its submitting agent.
template <>
inline constexpr bool detail::inline_rejection<parallel_scheduler> = true;

class parallel_scheduler::schedule_sender {
public:
  using sender_concept = sender_tag;
  explicit schedule_sender(const parallel_scheduler &scheduler) noexcept
      : scheduler_(scheduler) {}
  parallel_scheduler get_env() const noexcept { return scheduler_; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr ((requires { typename stop_token_of_t<E>; } && ...))
      return detail::parallel_signatures{};
    else
      return detail::unavailable_signatures{};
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

template <> struct scheduler_bulk_backend<parallel_scheduler> {
  static constexpr bool always_partition = false;
  static constexpr std::size_t scratch_bytes = parallel_scratch_bytes;

  static auto prepare(const parallel_scheduler &scheduler, std::size_t,
                      bulk_item_receiver_proxy &, bulk_form) noexcept {
    return parallel_resource_access::backend(scheduler);
  }

  template <bulk_form Form>
  static void start(const std::shared_ptr<parallel_scheduler_backend> &backend,
                    std::size_t work, bulk_item_receiver_proxy &receiver,
                    std::span<std::byte> storage) noexcept {
    auto active = backend;
    if constexpr (Form == bulk_form::chunked) {
      active->schedule_bulk_chunked(work, receiver, storage);
    } else {
      active->schedule_bulk_unchunked(work, receiver, storage);
    }
  }
};

template <> inline constexpr bool builtin_bulk_domain<parallel_domain> = true;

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
        parallel_bulk_data<Data, parallel_scheduler>{
            std::forward<S>(source).template get<0>(), std::move(scheduler)},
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

} // namespace flow::execution
