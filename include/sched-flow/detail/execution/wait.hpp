#pragma once

#include <sched-flow/detail/execution/loop.hpp>
#include <sched-flow/detail/execution/variants.hpp>

#include <concepts>
#include <exception>
#include <optional>
#include <system_error>
#include <type_traits>
#include <utility>

namespace sched_flow::v2::this_thread {

namespace detail {

namespace ex = sched_flow::v2::execution;

struct wait_environment {
  ex::run_loop *loop;

  auto query(ex::get_scheduler_t) const noexcept {
    return loop->get_scheduler();
  }

  auto query(ex::get_start_scheduler_t) const noexcept {
    return loop->get_scheduler();
  }

  auto query(ex::get_delegation_scheduler_t) const noexcept {
    return loop->get_scheduler();
  }
};

template <class S>
using wait_tuple =
    ex::value_types_of_t<S, wait_environment, ex::detail::decayed_tuple,
                         std::type_identity_t>;

template <class S> using wait_result = std::optional<wait_tuple<S>>;

template <class Tuple> struct wait_state {
  ex::run_loop loop;
  std::exception_ptr error;
  std::optional<Tuple> result;
};

template <class Tuple> struct wait_receiver {
  using receiver_concept = ex::receiver_tag;

  wait_state<Tuple> *state;

  wait_environment get_env() const noexcept { return {&state->loop}; }

  template <class... A>
    requires std::constructible_from<Tuple, A...>
  void set_value(A &&...args) && noexcept {
    try {
      state->result.emplace(std::forward<A>(args)...);
    } catch (...) {
      state->error = std::current_exception();
    }

    state->loop.finish();
  }

  template <class E>
    requires std::constructible_from<std::decay_t<E>, E> &&
             std::is_copy_constructible_v<std::decay_t<E>>
  void set_error(E &&error) && noexcept {
    state->error = ex::detail::as_exception_ptr(std::forward<E>(error));
    state->loop.finish();
  }

  void set_stopped() && noexcept { state->loop.finish(); }
};

template <class S> consteval auto wait_domain() {
  if constexpr (requires {
                  ex::get_completion_domain<ex::set_value_t>(
                      ex::get_env(std::declval<S>()), wait_environment{});
                }) {
    return std::type_identity<
        decltype(ex::get_completion_domain<ex::set_value_t>(
            ex::get_env(std::declval<S>()), wait_environment{}))>{};
  } else {
    return std::type_identity<ex::default_domain>{};
  }
}

template <class S>
using wait_domain_t = typename decltype(wait_domain<S>())::type;

template <class Tag, class S, class Result>
concept wait_applicable = requires(S &&source) {
  {
    ex::apply_sender(wait_domain_t<S>(), Tag(), std::forward<S>(source))
  } -> std::same_as<Result>;
};

} // namespace detail

struct sync_wait_t {
  template <execution::sender S>
    requires detail::wait_applicable<sync_wait_t, S, detail::wait_result<S>>
  auto operator()(S &&source) const -> detail::wait_result<S> {
    return execution::apply_sender(detail::wait_domain_t<S>(), sync_wait_t(),
                                   std::forward<S>(source));
  }

  template <execution::sender S>
    requires execution::detail::sender_to<
        S, detail::wait_receiver<detail::wait_tuple<S>>>
  static auto apply_sender(S &&source) -> detail::wait_result<S> {
    detail::wait_state<detail::wait_tuple<S>> state;

    auto operation = execution::connect(
        std::forward<S>(source),
        detail::wait_receiver<detail::wait_tuple<S>>{&state});
    execution::start(operation);
    state.loop.drive(execution::detail::current_wait_assist);
    if (state.error) {
      std::rethrow_exception(std::move(state.error));
    }

    return std::move(state.result);
  }
};

inline constexpr sync_wait_t sync_wait{};

namespace detail {

template <class S>
using wait_variant_result =
    std::optional<ex::value_types_of_t<S, wait_environment>>;

} // namespace detail

struct sync_wait_with_variant_t {
  template <execution::sender S>
    requires detail::wait_applicable<sync_wait_with_variant_t, S,
                                     detail::wait_variant_result<S>>
  auto operator()(S &&source) const -> detail::wait_variant_result<S> {
    return execution::apply_sender(detail::wait_domain_t<S>(),
                                   sync_wait_with_variant_t(),
                                   std::forward<S>(source));
  }

  template <execution::sender S>
    requires requires(S &&source) {
      sync_wait(execution::into_variant(std::forward<S>(source)));
    }
  static auto apply_sender(S &&source) -> detail::wait_variant_result<S> {
    auto result = sync_wait(execution::into_variant(std::forward<S>(source)));
    if (result) {
      return detail::wait_variant_result<S>(std::move(std::get<0>(*result)));
    }

    return std::nullopt;
  }
};

inline constexpr sync_wait_with_variant_t sync_wait_with_variant{};

} // namespace sched_flow::v2::this_thread
