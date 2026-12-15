#pragma once

#include <sched-flow/detail/execution/queries.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace sched_flow::v2::execution {

struct receiver_tag {};
struct operation_state_tag {};

namespace detail {

template <class R>
concept completion_receiver = !std::is_lvalue_reference_v<R> &&
                              !std::is_const_v<std::remove_reference_t<R>>;

} // namespace detail

struct set_value_t {
  template <detail::completion_receiver R, class... A>
    requires requires(R &&receiver, A &&...args) {
      {
        std::forward<R>(receiver).set_value(std::forward<A>(args)...)
      } noexcept -> std::same_as<void>;
    }
  constexpr void operator()(R &&receiver, A &&...args) const noexcept {
    std::forward<R>(receiver).set_value(std::forward<A>(args)...);
  }
};

struct set_error_t {
  template <detail::completion_receiver R, class E>
    requires requires(R &&receiver, E &&error) {
      {
        std::forward<R>(receiver).set_error(std::forward<E>(error))
      } noexcept -> std::same_as<void>;
    }
  constexpr void operator()(R &&receiver, E &&error) const noexcept {
    std::forward<R>(receiver).set_error(std::forward<E>(error));
  }
};

struct set_stopped_t {
  template <detail::completion_receiver R>
    requires requires(R &&receiver) {
      {
        std::forward<R>(receiver).set_stopped()
      } noexcept -> std::same_as<void>;
    }
  constexpr void operator()(R &&receiver) const noexcept {
    std::forward<R>(receiver).set_stopped();
  }
};

inline constexpr set_value_t set_value{};
inline constexpr set_error_t set_error{};
inline constexpr set_stopped_t set_stopped{};

template <class R>
concept receiver =
    std::derived_from<typename std::remove_cvref_t<R>::receiver_concept,
                      receiver_tag> &&
    requires(const std::remove_cvref_t<R> &destination) {
      { get_env(destination) } -> detail::queryable;
    } && std::move_constructible<std::remove_cvref_t<R>> &&
    std::constructible_from<std::remove_cvref_t<R>, R> &&
    std::is_nothrow_move_constructible_v<std::remove_cvref_t<R>>;

template <class R, class ChildOp>
concept inlinable_receiver = receiver<R> && requires(ChildOp *child) {
  {
    std::remove_cvref_t<R>::make_receiver_for(child)
  } noexcept -> std::same_as<std::remove_cvref_t<R>>;
};

struct start_t {
  template <class O>
    requires(!std::is_const_v<O>) && requires(O &operation) {
      { operation.start() } noexcept -> std::same_as<void>;
    }
  constexpr void operator()(O &operation) const noexcept {
    operation.start();
  }
};

inline constexpr start_t start{};

template <class O>
concept operation_state = std::derived_from<typename O::operation_state_concept,
                                            operation_state_tag> &&
                          requires(O &operation) { start(operation); };

} // namespace sched_flow::v2::execution
