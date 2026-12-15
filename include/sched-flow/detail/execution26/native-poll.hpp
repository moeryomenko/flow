#pragma once

#include <sched-flow/execution26.hpp>
#include <sched-flow/hosted.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace sched_flow::execution26::detail {

template <class Token> class native_poll_token {
public:
  explicit native_poll_token(Token token) noexcept : token_(std::move(token)) {}

  template <class Fn> class callback_type {
  public:
    template <class Initializer>
    explicit callback_type(
        const native_poll_token &token,
        Initializer &&init) noexcept(std::
                                         is_nothrow_constructible_v<
                                             stop_callback_for_t<Token, Fn>,
                                             const Token &, Initializer>)
        : callback_(token.token_, std::forward<Initializer>(init)) {}

  private:
    stop_callback_for_t<Token, Fn> callback_;
  };

  bool stop_requested() const noexcept { return token_.stop_requested(); }
  bool stop_possible() const noexcept { return token_.stop_possible(); }

  bool operator==(const native_poll_token &) const noexcept = default;

private:
  Token token_;
};

template <class R> struct native_poll_environment {
  const R *receiver;

  auto query(sched_flow::get_stop_token_t) const noexcept {
    using Token = stop_token_of_t<env_of_t<R>>;
    if constexpr (unstoppable_token<Token>) {
      return sched_flow::never_stop_token{};
    } else if constexpr (sched_flow::stoppable_token<Token>) {
      return auto(execution26::get_stop_token(execution26::get_env(*receiver)));
    } else {
      return native_poll_token<Token>(
          execution26::get_stop_token(execution26::get_env(*receiver)));
    }
  }
};

template <class R> struct native_poll_receiver {
  using receiver_concept = execution::receiver_t;

  R receiver;

  native_poll_environment<R> get_env() const noexcept { return {&receiver}; }

  template <class... A> void set_value(A &&...args) && noexcept {
    execution26::set_value(std::move(receiver), std::forward<A>(args)...);
  }

  template <class E> void set_error(E &&error) && noexcept {
    execution26::set_error(std::move(receiver), std::forward<E>(error));
  }

  void set_stopped() && noexcept {
    execution26::set_stopped(std::move(receiver));
  }
};

template <class Native, class R> class native_poll_operation {
  using Proxy = native_poll_receiver<R>;

public:
  using operation_state_concept = operation_state_tag;

  template <class N, class Receiver>
  native_poll_operation(N &&source, Receiver &&receiver) noexcept(
      noexcept(execution::connect(std::forward<N>(source),
                                  Proxy{std::forward<Receiver>(receiver)})))
      : child_(execution::connect(std::forward<N>(source),
                                  Proxy{std::forward<Receiver>(receiver)})) {}

  native_poll_operation(native_poll_operation &&) = delete;

  void start() & noexcept { execution::start(child_); }

private:
  execution::connect_result_t<Native, Proxy> child_;
};

template <class Native, class Sigs, class Attrs = env<>>
class native_poll_sender {
public:
  using sender_concept = sender_tag;

  explicit native_poll_sender(Native native,
                              Attrs attributes = Attrs{}) noexcept
      : native_(std::move(native)), attributes_(std::move(attributes)) {}

  auto get_env() const noexcept -> Attrs { return attributes_; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() -> Sigs {
    if constexpr (!(requires { typename stop_token_of_t<E>; } && ...)) {
      throw invalid_signatures{};
    }

    return {};
  }

  template <class Self, receiver R>
    requires receiver_of<R, Sigs> &&
             requires { typename stop_token_of_t<env_of_t<R>>; }
  auto connect(this Self &&self, R &&receiver) noexcept(noexcept(
      native_poll_operation<decltype(std::forward_like<Self>(self.native_)),
                            std::remove_cvref_t<R>>{
          std::forward_like<Self>(self.native_), std::forward<R>(receiver)})) {
    return native_poll_operation<decltype(std::forward_like<Self>(
                                     self.native_)),
                                 std::remove_cvref_t<R>>{
        std::forward_like<Self>(self.native_), std::forward<R>(receiver)};
  }

private:
  [[no_unique_address]] Native native_;
  [[no_unique_address]] Attrs attributes_;
};

template <class Sigs, class Native, class Attrs = env<>>
auto make_native_poll_sender(Native source,
                             Attrs attributes = Attrs{}) noexcept {
  return native_poll_sender<Native, Sigs, Attrs>{std::move(source),
                                                 std::move(attributes)};
}

} // namespace sched_flow::execution26::detail
