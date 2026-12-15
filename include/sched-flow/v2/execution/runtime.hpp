#pragma once

#include <sched-flow/v2/execution/hosted.hpp>
#include <sched-flow/runtime.hpp>

#include <concepts>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace sched_flow::v2::execution {

namespace detail {

using managed_signatures =
    completion_signatures<set_value_t(runtime_flow_report),
                          set_error_t(flow::flow_error),
                          set_error_t(runtime_flow_failure), set_stopped_t()>;

using native_flow_sender = decltype(std::declval<const runtime &>().submit_flow(
    std::declval<runtime_flow_submission_view>()));

struct forward_managed_stop {
  std::shared_ptr<inplace_stop_source> source;

  void operator()() const noexcept {
    // The operation can remove this callback from within a stop request.
    auto active_source = source;
    active_source->request_stop();
  }
};

template <class E>
concept managed_stop_environment =
    requires { typename stop_token_of_t<E>; } &&
    (unstoppable_token<stop_token_of_t<E>> || requires {
      requires std::constructible_from<
          stop_callback_for_t<stop_token_of_t<E>, forward_managed_stop>,
          decltype(get_stop_token(std::declval<E>())), forward_managed_stop>;
    });

template <class R> class managed_stop_state {
  using Token = stop_token_of_t<env_of_t<R>>;
  using Callback = stop_callback_for_t<Token, forward_managed_stop>;

public:
  template <class Receiver>
  explicit managed_stop_state(Receiver &&receiver)
      : receiver_(std::forward<Receiver>(receiver)),
        source_(std::make_shared<inplace_stop_source>()),
        callback_(std::in_place,
                  get_stop_token(get_env(std::as_const(receiver_))),
                  forward_managed_stop{source_}) {}

  inplace_stop_token token() const noexcept { return source_->get_token(); }

  auto retain_source() const noexcept { return source_; }

  template <class Channel, class... A>
  void complete(Channel channel, A &&...args) noexcept {
    callback_.reset();
    channel(std::move(receiver_), std::forward<A>(args)...);
  }

private:
  R receiver_;
  std::shared_ptr<inplace_stop_source> source_;
  std::optional<Callback> callback_;
};

struct native_managed_environment {
  inplace_stop_token token;

  inplace_stop_token query(sched_flow::get_stop_token_t) const noexcept {
    return token;
  }
};

template <class R> struct managed_stop_receiver {
  using receiver_concept = ::sched_flow::execution::receiver_t;

  managed_stop_state<R> *state;

  native_managed_environment get_env() const noexcept {
    return {state->token()};
  }

  template <class... A> void set_value(A &&...args) && noexcept {
    state->complete(execution::set_value, std::forward<A>(args)...);
  }

  template <class E> void set_error(E &&error) && noexcept {
    state->complete(execution::set_error, std::forward<E>(error));
  }

  void set_stopped() && noexcept { state->complete(execution::set_stopped); }
};

template <class R> class managed_stop_operation {
  using Proxy = managed_stop_receiver<R>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  managed_stop_operation(native_flow_sender &&source, Receiver &&receiver)
      : stop_(std::forward<Receiver>(receiver)),
        child_(::sched_flow::execution::connect(std::move(source),
                                                Proxy{&stop_})) {}

  managed_stop_operation(managed_stop_operation &&) = delete;

  void start() & noexcept {
    // Native publication can complete before its submitting frame returns.
    auto keep_source = stop_.retain_source();
    ::sched_flow::execution::start(child_);
  }

private:
  managed_stop_state<R> stop_;
  ::sched_flow::execution::connect_result_t<native_flow_sender, Proxy> child_;
};

class managed_flow_sender {
public:
  using sender_concept = sender_tag;

  explicit managed_flow_sender(native_flow_sender &&native) noexcept
      : native_(std::move(native)) {}

  template <class Self, class... E>
  static consteval auto get_completion_signatures() -> managed_signatures {
    if constexpr (!(managed_stop_environment<E> && ...)) {
      throw invalid_signatures{};
    }

    return {};
  }

  template <receiver R>
    requires receiver_of<R, managed_signatures> &&
             managed_stop_environment<env_of_t<R>>
  auto connect(R &&receiver) && noexcept(connect_is_nothrow<R>()) {
    if constexpr (unstoppable_token<stop_token_of_t<env_of_t<R>>>) {
      return native_poll_operation<native_flow_sender, std::remove_cvref_t<R>>{
          std::move(native_), std::forward<R>(receiver)};
    } else {
      return managed_stop_operation<std::remove_cvref_t<R>>{
          std::move(native_), std::forward<R>(receiver)};
    }
  }

private:
  template <class R> static consteval bool connect_is_nothrow() {
    if constexpr (unstoppable_token<stop_token_of_t<env_of_t<R>>>) {
      return noexcept(
          native_poll_operation<native_flow_sender, std::remove_cvref_t<R>>{
              std::declval<native_flow_sender>(), std::declval<R>()});
    } else {
      return false;
    }
  }

  native_flow_sender native_;
};

} // namespace detail

inline auto enqueue(const io::scheduler &resource) noexcept {
  using Signatures =
      completion_signatures<set_value_t(), set_error_t(runtime_error),
                            set_stopped_t()>;

  return detail::make_native_poll_sender<Signatures>(resource.schedule());
}

inline auto submit_flow(const runtime &resource,
                        runtime_flow_submission_view submission) noexcept {
  return detail::managed_flow_sender(resource.submit_flow(submission));
}

} // namespace sched_flow::v2::execution
