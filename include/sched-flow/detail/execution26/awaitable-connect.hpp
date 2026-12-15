#pragma once

#include <sched-flow/detail/execution26/awaitable-types.hpp>
#include <sched-flow/detail/execution26/operations.hpp>

#include <coroutine>
#include <exception>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sched_flow::execution26::detail {

template <class S, class R> struct awaitable_operation {
  using operation_state_concept = operation_state_tag;

  struct promise_type : member_await_transform<promise_type> {
    promise_type(S &, R &target) noexcept : target(target) {}

    auto get_return_object() noexcept {
      return awaitable_operation(
          std::coroutine_handle<promise_type>::from_promise(*this));
    }
    std::suspend_always initial_suspend() const noexcept { return {}; }
    [[noreturn]] std::suspend_always final_suspend() const noexcept {
      std::terminate();
    }
    [[noreturn]] void return_void() const noexcept { std::terminate(); }
    [[noreturn]] void unhandled_exception() const noexcept { std::terminate(); }
    std::coroutine_handle<> unhandled_stopped() noexcept {
      execution26::set_stopped(std::move(target));
      return std::noop_coroutine();
    }
    decltype(auto) get_env() const noexcept {
      return execution26::get_env(target);
    }

    R &target;
  };

  explicit awaitable_operation(std::coroutine_handle<> handle) noexcept
      : handle_(handle) {}
  awaitable_operation(awaitable_operation &&) = delete;
  ~awaitable_operation() { handle_.destroy(); }
  void start() & noexcept { handle_.resume(); }

private:
  std::coroutine_handle<> handle_;
};

template <class Channel, class... A> struct suspend_completion {
  std::tuple<A &&...> arguments;

  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<>) noexcept {
    std::apply(Channel{}, std::move(arguments));
  }
  [[noreturn]] void await_resume() const noexcept { std::terminate(); }
};

template <class Channel, class... A>
auto suspend_and_complete(Channel, A &&...args) noexcept {
  return suspend_completion<Channel, A...>{
      std::forward_as_tuple(std::forward<A>(args)...)};
}

template <class S, class R>
  requires is_awaitable<S, typename awaitable_operation<S, R>::promise_type>
awaitable_operation<S, R> connect_awaitable(S source, R receiver) {
  using Promise = typename awaitable_operation<S, R>::promise_type;

  std::exception_ptr error;
  try {
    if constexpr (std::is_void_v<await_result_t<S, Promise>>) {
      co_await std::move(source);
      co_await suspend_and_complete(execution26::set_value,
                                    std::move(receiver));
    } else {
      co_await suspend_and_complete(execution26::set_value, std::move(receiver),
                                    co_await std::move(source));
    }
  } catch (...) {
    error = std::current_exception();
  }

  co_await suspend_and_complete(execution26::set_error, std::move(receiver),
                                std::move(error));
}

} // namespace sched_flow::execution26::detail
