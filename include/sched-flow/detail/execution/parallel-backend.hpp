#pragma once

#include <sched-flow/detail/execution/queries.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>

namespace sched_flow::v2::execution::parallel_scheduler_replacement {

struct receiver_proxy {
  virtual void set_value() noexcept = 0;
  virtual void set_error(std::exception_ptr) noexcept = 0;
  virtual void set_stopped() noexcept = 0;

  template <class P, class Query>
    requires std::is_class_v<Query>
  std::optional<P> try_query(Query) const noexcept {
    static_assert(std::is_object_v<P> && !std::is_array_v<P> &&
                  std::same_as<std::remove_cv_t<P>, P>);
    if constexpr (std::same_as<Query, get_stop_token_t> &&
                  std::same_as<P, inplace_stop_token>) {
      return query_stop_token();
    } else {
      return std::nullopt;
    }
  }

protected:
  ~receiver_proxy() = default;
  virtual std::optional<inplace_stop_token> query_stop_token() const noexcept {
    return std::nullopt;
  }
};

struct bulk_item_receiver_proxy : receiver_proxy {
  virtual void execute(std::size_t begin, std::size_t end) noexcept = 0;
};

struct parallel_scheduler_backend {
  virtual ~parallel_scheduler_backend() = default;
  virtual void schedule(receiver_proxy &, std::span<std::byte>) noexcept = 0;
  virtual void schedule_bulk_chunked(std::size_t, bulk_item_receiver_proxy &,
                                     std::span<std::byte>) noexcept = 0;
  virtual void schedule_bulk_unchunked(std::size_t, bulk_item_receiver_proxy &,
                                       std::span<std::byte>) noexcept = 0;
};

std::shared_ptr<parallel_scheduler_backend> query_parallel_scheduler_backend();

} // namespace sched_flow::v2::execution::parallel_scheduler_replacement
