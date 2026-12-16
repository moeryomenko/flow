#pragma once

#include <sched-flow/detail/native-execution.hpp>
#include <sched-flow/hosted.hpp>

#include <concepts>
#include <exception>
#include <optional>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace sched_flow::wait_detail {

namespace detail {

struct wait_env {
  native_detail::run_loop *loop;

  auto query(native_detail::get_scheduler_t) const noexcept {
    if constexpr (native_detail::detail::execution_exceptions) {
      return loop->get_scheduler();
    } else {
      return loop->get_static_scheduler();
    }
  }

  auto query(native_detail::get_delegation_scheduler_t) const noexcept {
    return query(native_detail::get_scheduler_t{});
  }
};

template <class S>
using wait_tuple = native_detail::value_types_of_t<
    S, wait_env, native_detail::detail::owned_tuple, std::type_identity_t>;

template <class S>
  requires std::constructible_from<wait_tuple<S>, wait_tuple<S>> &&
               (native_detail::detail::execution_exceptions ||
                std::is_nothrow_move_constructible_v<wait_tuple<S>>)
using wait_result = std::optional<wait_tuple<S>>;

template <class Tuple> struct wait_state {
  native_detail::run_loop loop;
  std::optional<Tuple> result;
  std::exception_ptr error;
};

template <class Tuple> struct wait_receiver {
  using receiver_concept = native_detail::receiver_t;
  wait_state<Tuple> *state;

  wait_env get_env() const noexcept { return {&state->loop}; }

  template <class... Args>
    requires std::constructible_from<Tuple, Args...> &&
             (native_detail::detail::execution_exceptions ||
              std::is_nothrow_constructible_v<Tuple, Args...>)
  void set_value(Args &&...args) && noexcept {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    if constexpr (!std::is_nothrow_constructible_v<Tuple, Args...>) {
      try {
        state->result.emplace(std::forward<Args>(args)...);
      } catch (...) {
        state->error = std::current_exception();
      }
    } else
#endif
    {
      state->result.emplace(std::forward<Args>(args)...);
    }

    state->loop.finish();
  }

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
  template <class Error>
    requires std::constructible_from<std::decay_t<Error>, Error> &&
             std::is_copy_constructible_v<std::decay_t<Error>>
  void set_error(Error &&error) && noexcept {
    using E = std::decay_t<Error>;
    if constexpr (std::same_as<E, std::exception_ptr>) {
      state->error = std::forward<Error>(error);
      if (!state->error) {
        std::terminate();
      }
    } else {
      // Capture a failure to construct the mapped exception as well.
      try {
        if constexpr (std::same_as<E, std::error_code>) {
          state->error = std::make_exception_ptr(std::system_error(error));
        } else {
          state->error = std::make_exception_ptr(std::forward<Error>(error));
        }
      } catch (...) {
        state->error = std::current_exception();
      }
    }

    state->loop.finish();
  }
#endif

  void set_stopped() && noexcept { state->loop.finish(); }
};

template <class S> using wait_receiver_t = wait_receiver<wait_tuple<S>>;

template <class S>
using wait_domain = decltype(native_detail::detail::get_domain_early(
    std::declval<const std::remove_reference_t<S> &>()));

template <class S, class Tag, class Result>
concept wait_dispatch =
    requires {
      {
        native_detail::apply_sender(wait_domain<S>{}, Tag{}, std::declval<S>())
      } -> std::same_as<Result>;
    } && (native_detail::detail::execution_exceptions ||
          noexcept(native_detail::apply_sender(wait_domain<S>{}, Tag{},
                                               std::declval<S>())));

} // namespace detail

struct sync_wait_t {
  template <class S>
    requires detail::wait_dispatch<S, sync_wait_t, detail::wait_result<S>>
  auto operator()(S &&source) const
      noexcept(noexcept(native_detail::apply_sender(detail::wait_domain<S>{},
                                                    *this,
                                                    std::forward<S>(source))))
          -> detail::wait_result<S> {
    return native_detail::apply_sender(detail::wait_domain<S>{}, *this,
                                       std::forward<S>(source));
  }

  template <class S>
    requires native_detail::sender_to<S, detail::wait_receiver_t<S>> &&
             (native_detail::detail::execution_exceptions ||
              noexcept(native_detail::connect(std::declval<S>(),
                                              detail::wait_receiver_t<S>{})))
  static auto apply_sender(S &&source) noexcept(
      !native_detail::detail::execution_exceptions) -> detail::wait_result<S> {
    detail::wait_state<detail::wait_tuple<S>> state;

    auto op = native_detail::connect(std::forward<S>(source),
                                     detail::wait_receiver_t<S>{&state});
    native_detail::start(op);
    state.loop.run();
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    if (state.error) {
      std::rethrow_exception(state.error);
    }
#endif
    return std::move(state.result);
  }
};

inline constexpr sync_wait_t sync_wait{};

namespace detail {

template <class S>
using normalized_sender =
    decltype(native_detail::into_variant(std::declval<S>()));

template <class T> inline constexpr bool is_tuple = false;
template <class... Args>
inline constexpr bool is_tuple<std::tuple<Args...>> = true;

template <class T> struct variant_wait_result {};
template <class... Values>
  requires(is_tuple<Values> && ...)
struct variant_wait_result<std::tuple<std::variant<Values...>>> {
  using type = std::optional<std::variant<Values...>>;
};

template <class S>
using variant_result =
    typename variant_wait_result<wait_tuple<normalized_sender<S>>>::type;

} // namespace detail

struct sync_wait_with_variant_t {
  template <class S>
    requires detail::wait_dispatch<S, sync_wait_with_variant_t,
                                   detail::variant_result<S>>
  auto operator()(S &&source) const
      noexcept(noexcept(native_detail::apply_sender(detail::wait_domain<S>{},
                                                    *this,
                                                    std::forward<S>(source))))
          -> detail::variant_result<S> {
    return native_detail::apply_sender(detail::wait_domain<S>{}, *this,
                                       std::forward<S>(source));
  }

  template <class S>
    requires requires(S &&source) {
      sync_wait(native_detail::into_variant(std::forward<S>(source)));
    }
  static auto apply_sender(S &&source) noexcept(
      !native_detail::detail::execution_exceptions)
      -> detail::variant_result<S> {
    if (auto result =
            sync_wait(native_detail::into_variant(std::forward<S>(source)))) {
      return detail::variant_result<S>(std::in_place,
                                       std::get<0>(std::move(*result)));
    }

    return std::nullopt;
  }
};

inline constexpr sync_wait_with_variant_t sync_wait_with_variant{};

} // namespace sched_flow::wait_detail
