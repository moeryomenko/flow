#pragma once

#include <sched-flow/detail/execution/wait-assist.hpp>
#include <sched-flow/detail/execution/protocol.hpp>
#include <sched-flow/detail/native-execution.hpp>

#include <optional>
#include <memory>

#include <concepts>
#include <type_traits>
#include <utility>

namespace flow::execution::detail {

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

  Token original() const noexcept { return token_; }
  bool stop_requested() const noexcept { return token_.stop_requested(); }
  bool stop_possible() const noexcept { return token_.stop_possible(); }

  bool operator==(const native_poll_token &) const noexcept = default;

private:
  Token token_;
};

namespace native = ::sched_flow::native_detail;

// Preserve the original environment through native forwarding layers.
// Query the receiver each time so reference environments are never copied.
struct parent_environment {
  static constexpr bool
  query(const ::sched_flow::forwarding_query_t &) noexcept {
    return true;
  }
};

template <class E> decltype(auto) parent_of(const E &e) noexcept {
  if constexpr (requires { e.query(parent_environment{}); }) {
    return e.query(parent_environment{});
  } else if constexpr (requires { typename E::erased_environment; }) {
    return auto(e);
  } else {
    return env<>{};
  }
}

template <class T> auto original_token(T token) noexcept { return token; }
template <class T> auto original_token(native_poll_token<T> token) noexcept {
  return token.original();
}

template <class E> struct child_environment {
  E environment;
  // A property query may return a reference into a by-value environment.
  [[no_unique_address]] decltype(parent_of(std::declval<const E &>())) parent =
      parent_of(environment);

  auto query(get_stop_token_t) const noexcept {
    if constexpr (requires { environment.query(execution::get_stop_token); }) {
      return execution::get_stop_token(environment);
    } else {
      return original_token(::sched_flow::get_stop_token(environment));
    }
  }

  template <forwarding_query_type Q, class... A>
    requires(!std::same_as<Q, get_stop_token_t>) &&
            requires(const E &e, Q q, A &&...args) {
              parent_of(e).query(q, std::forward<A>(args)...);
            }
  decltype(auto) query(Q q, A &&...args) const noexcept(
      noexcept(std::as_const(parent).query(q, std::forward<A>(args)...))) {
    return std::as_const(parent).query(q, std::forward<A>(args)...);
  }
};

template <class Sig> struct child_signature;
template <class... A> struct child_signature<set_value_t(A...)> {
  using type = native::set_value_t(A...);
};
template <class T> struct child_signature<set_error_t(T)> {
  using type = native::set_error_t(T);
};
template <> struct child_signature<set_stopped_t()> {
  using type = native::set_stopped_t();
};
template <class... Sigs>
auto native_signatures(completion_signatures<Sigs...>)
    -> native::completion_signatures<typename child_signature<Sigs>::type...>;

template <class R> struct child_destination {
  using receiver_concept = receiver_tag;
  R destination;

  auto get_env() const noexcept {
    return child_environment<native::env_of_t<R>>{native::get_env(destination)};
  }
  void set_value(auto &&...args) && noexcept {
    native::set_value(std::move(destination),
                      std::forward<decltype(args)>(args)...);
  }
  void set_error(auto &&error) && noexcept {
    native::set_error(std::move(destination),
                      std::forward<decltype(error)>(error));
  }
  void set_stopped() && noexcept {
    native::set_stopped(std::move(destination));
  }
};

template <class Op> struct child_operation {
  using operation_state_concept = native::operation_state_t;
  Op operation;
  void start() & noexcept { execution::start(operation); }
};

template <class S, class Attributes = native::empty_env> struct native_child {
  using sender_concept = native::sender_t;
  S source;
  [[no_unique_address]] Attributes attributes;

  template <class Self> static decltype(auto) child(Self &&self) noexcept {
    if constexpr (std::is_reference_v<S>)
      return std::forward<S>(self.source);
    else
      return std::forward_like<Self>(self.source);
  }

  const Attributes &get_env() const noexcept { return attributes; }

  template <class Self, class E>
  auto get_completion_signatures(this Self &&, E &&)
      -> decltype(native_signatures(
          completion_signatures_of_t<decltype(child(std::declval<Self>())),
                                     child_environment<E>>{}));

  template <class Self, class R>
    requires sender_to<decltype(child(std::declval<Self>())),
                       child_destination<std::decay_t<R>>>
  auto connect(this Self &&self, R &&destination) noexcept(
      noexcept(execution::connect(child(std::forward<Self>(self)),
                                  child_destination<std::decay_t<R>>{
                                      std::forward<R>(destination)}))) {
    return child_operation{execution::connect(
        child(std::forward<Self>(self)),
        child_destination<std::decay_t<R>>{std::forward<R>(destination)})};
  }
};

template <class S> struct delivery_scheduler {
  using scheduler_concept = native::scheduler_t;
  S scheduler;

  bool operator==(const delivery_scheduler &) const noexcept = default;
  auto query(
      native::get_completion_scheduler_t<native::set_value_t>) const noexcept {
    return *this;
  }

  auto schedule() const noexcept(noexcept(execution::schedule(scheduler)) &&
                                 std::is_nothrow_copy_constructible_v<S>) {
    return native_child{execution::schedule(scheduler), *this};
  }

  template <class D>
    requires requires(const S &s, D d) { s.schedule_after(d); }
  auto schedule_after(D delay) const {
    return native_child{scheduler.schedule_after(delay), *this};
  }
};

template <class R> struct native_poll_environment {
  const R *receiver;

  decltype(auto) query(parent_environment) const noexcept {
    return execution::get_env(*receiver);
  }

  // Erased query contracts store values. Never return references to
  // properties of a temporary environment across this boundary.
  template <class Q>
    requires forwarding_query_type<Q> && requires(const R &r, Q q) {
      { auto(execution::get_env(r).query(q)) } noexcept;
    }
  auto query(Q q) const noexcept {
    return execution::get_env(*receiver).query(q);
  }

  auto query(native::get_scheduler_t) const noexcept
    requires requires(const R &r) {
      {
        delivery_scheduler{execution::get_scheduler(execution::get_env(r))}
      } noexcept;
    }
  {
    return delivery_scheduler{
        execution::get_scheduler(execution::get_env(*receiver))};
  }

  auto query(::sched_flow::get_allocator_t) const noexcept
    requires requires(const R &r) {
      { auto(execution::get_allocator(execution::get_env(r))) } noexcept;
    }
  {
    return execution::get_allocator(execution::get_env(*receiver));
  }

  auto query(sched_flow::get_stop_token_t) const noexcept {
    using Token = stop_token_of_t<env_of_t<R>>;
    if constexpr (unstoppable_token<Token>) {
      return sched_flow::never_stop_token{};
    } else if constexpr (sched_flow::stoppable_token<Token>) {
      return auto(execution::get_stop_token(execution::get_env(*receiver)));
    } else {
      return native_poll_token<Token>(
          execution::get_stop_token(execution::get_env(*receiver)));
    }
  }
};

template <class R, bool Assist> struct native_poll_receiver {
  using receiver_concept = ::sched_flow::native_detail::receiver_t;

  R *receiver;

  native_poll_environment<R> get_env() const noexcept { return {receiver}; }

  template <class... A> void set_value(A &&...args) && noexcept {
    complete(execution::set_value, std::forward<A>(args)...);
  }

  template <class E> void set_error(E &&error) && noexcept {
    complete(execution::set_error, std::forward<E>(error));
  }

  void set_stopped() && noexcept { complete(execution::set_stopped); }

private:
  template <class Channel, class... A>
  void complete(Channel channel, A &&...args) noexcept {
    if constexpr (Assist) {
      auto assist = hosted_wait_assist();
      if (assist.agent) {
        const wait_assist_scope scope(assist);
        channel(std::move(*receiver), std::forward<A>(args)...);

        return;
      }
    }

    channel(std::move(*receiver), std::forward<A>(args)...);
  }
};

template <class Native, class R, bool Assist>
concept native_poll_connectable = requires(Native &&source) {
  ::sched_flow::native_detail::connect(std::forward<Native>(source),
                                       native_poll_receiver<R, Assist>{});
};

template <class Native, class R, bool Assist = false>
  requires native_poll_connectable<Native, R, Assist>
class native_poll_operation {
  using Proxy = native_poll_receiver<R, Assist>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  native_poll_operation(Native &&source, Receiver &&receiver) noexcept(
      std::is_nothrow_constructible_v<R, Receiver> &&
      noexcept(::sched_flow::native_detail::connect(std::declval<Native>(),
                                                    Proxy{})))
      : receiver_(std::forward<Receiver>(receiver)),
        child_(::sched_flow::native_detail::connect(
            std::forward<Native>(source), Proxy{&receiver_})) {}

  native_poll_operation(native_poll_operation &&) = delete;

  void start() & noexcept { ::sched_flow::native_detail::start(child_); }

private:
  R receiver_;
  ::sched_flow::native_detail::connect_result_t<Native, Proxy> child_;
};

template <class Native, class Sigs, bool Assist, class Attrs>
class native_poll_sender {
  template <class Self>
  using native_category =
      decltype(std::forward_like<Self>(std::declval<Native &>()));

public:
  using sender_concept = sender_tag;

  explicit native_poll_sender(
      Native native,
      Attrs attributes =
          Attrs{}) noexcept(std::is_nothrow_move_constructible_v<Native> &&
                            std::is_nothrow_move_constructible_v<Attrs>)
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
             requires { typename stop_token_of_t<env_of_t<R>>; } &&
             native_poll_connectable<native_category<Self>,
                                     std::remove_cvref_t<R>, Assist>
  auto connect(this Self &&self, R &&receiver) noexcept(
      noexcept(native_poll_operation<native_category<Self>,
                                     std::remove_cvref_t<R>, Assist>{
          std::forward_like<Self>(self.native_), std::forward<R>(receiver)})) {
    return native_poll_operation<native_category<Self>, std::remove_cvref_t<R>,
                                 Assist>{std::forward_like<Self>(self.native_),
                                         std::forward<R>(receiver)};
  }

private:
  [[no_unique_address]] Native native_;
  [[no_unique_address]] Attrs attributes_;
};

template <class Sigs, bool Assist = false, class Native, class Attrs = env<>>
auto make_native_poll_sender(
    Native source,
    Attrs attributes =
        Attrs{}) noexcept(std::is_nothrow_move_constructible_v<Native> &&
                          std::is_nothrow_move_constructible_v<Attrs>) {
  return native_poll_sender<Native, Sigs, Assist, Attrs>{std::move(source),
                                                         std::move(attributes)};
}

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
        source_(make_stop_source(receiver_)),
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
  static auto make_stop_source(const R &receiver) {
    if constexpr (requires { get_allocator(get_env(receiver)); }) {
      return std::allocate_shared<inplace_stop_source>(
          get_allocator(get_env(receiver)));
    } else {
      return std::make_shared<inplace_stop_source>();
    }
  }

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
  using receiver_concept = ::sched_flow::native_detail::receiver_t;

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

template <class Native, class R> class managed_stop_operation {
  using Proxy = managed_stop_receiver<R>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  managed_stop_operation(Native &&source, Receiver &&receiver)
      : stop_(std::forward<Receiver>(receiver)),
        child_(::sched_flow::native_detail::connect(std::move(source),
                                                    Proxy{&stop_})) {}

  managed_stop_operation(managed_stop_operation &&) = delete;

  void start() & noexcept {
    // Native publication can complete before its submitting frame returns.
    auto keep_source = stop_.retain_source();
    ::sched_flow::native_detail::start(child_);
  }

private:
  managed_stop_state<R> stop_;
  ::sched_flow::native_detail::connect_result_t<Native, Proxy> child_;
};

template <class Native, class Sigs> class managed_sender {
public:
  using sender_concept = sender_tag;

  explicit managed_sender(Native &&native) noexcept
      : native_(std::move(native)) {}

  template <class Self, class... E>
  static consteval auto get_completion_signatures() -> Sigs {
    if constexpr (!(managed_stop_environment<E> && ...)) {
      throw invalid_signatures{};
    }

    return {};
  }

  template <receiver R>
    requires receiver_of<R, Sigs> && managed_stop_environment<env_of_t<R>>
  auto connect(R &&receiver) && noexcept(connect_is_nothrow<R>()) {
    if constexpr (unstoppable_token<stop_token_of_t<env_of_t<R>>>) {
      return native_poll_operation<Native, std::remove_cvref_t<R>>{
          std::move(native_), std::forward<R>(receiver)};
    } else {
      return managed_stop_operation<Native, std::remove_cvref_t<R>>{
          std::move(native_), std::forward<R>(receiver)};
    }
  }

private:
  template <class R> static consteval bool connect_is_nothrow() {
    if constexpr (unstoppable_token<stop_token_of_t<env_of_t<R>>>) {
      return noexcept(native_poll_operation<Native, std::remove_cvref_t<R>>{
          std::declval<Native>(), std::declval<R>()});
    } else {
      return false;
    }
  }

  Native native_;
};

template <class Sig> struct resource_signature;
template <class... A> struct resource_signature<native::set_value_t(A...)> {
  using type = set_value_t(A...);
};
template <class T> struct resource_signature<native::set_error_t(T)> {
  using type = set_error_t(T);
};
template <> struct resource_signature<native::set_stopped_t()> {
  using type = set_stopped_t();
};
template <class... Sigs>
constexpr auto public_signatures(native::completion_signatures<Sigs...>)
    -> completion_signatures<typename resource_signature<Sigs>::type...> {
  return {};
}

template <class S>
concept resource_source = native::detail::bound_resource<S>;

template <class S>
using contract_of = native::detail::resource_access::contract<S>;
using native::detail::resource_kind;

template <class E> struct environment_probe {
  E get_env() const noexcept;
};

template <class S> class extension_sender {
  S source;

public:
  using sender_concept = sender_tag;
  explicit extension_sender(S input) noexcept(
      std::is_nothrow_move_constructible_v<S>)
      : source(std::move(input)) {}

  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    using Child = decltype(std::forward_like<Self>(std::declval<S &>()));

    using Env = native_poll_environment<environment_probe<E>>;
    if constexpr (native::sender_in<Child, Env>) {
      return public_signatures(
          native::completion_signatures_of_t<Child, Env>{});
    } else {
      throw invalid_signatures{};
      return completion_signatures<>{};
    }
  }

  template <class Self, receiver R>
    requires native_poll_connectable<
        decltype(std::forward_like<Self>(std::declval<S &>())), std::decay_t<R>,
        false>
  auto connect(this Self &&self, R &&destination) {
    using Child = decltype(std::forward_like<Self>(self.source));

    return native_poll_operation<Child, std::decay_t<R>>{
        std::forward_like<Self>(self.source), std::forward<R>(destination)};
  }
};

template <resource_source S>
auto bind_resource(S source) noexcept(std::is_nothrow_move_constructible_v<S>) {
  if constexpr (contract_of<S>::kind == resource_kind::queued) {
    return extension_sender<S>{std::move(source)};
  } else {
    using Sigs =
        decltype(public_signatures(typename contract_of<S>::signatures{}));
    if constexpr (contract_of<S>::kind == resource_kind::managed) {
      return managed_sender<S, Sigs>{std::move(source)};
    } else {
      return make_native_poll_sender<Sigs>(std::move(source));
    }
  }
}

struct resource_tag {
  template <class S, class E>
    requires(contract_of<S>::kind == resource_kind::reusable ||
             std::same_as<S, std::remove_cvref_t<S>>)
  static auto transform_sender(set_value_t, S &&source, const E &) noexcept(
      noexcept(bind_resource(std::forward<S>(source)))) {
    return bind_resource(std::forward<S>(source));
  }
};

template <resource_source S> struct expression_tag<S> {
  using type = resource_tag;
};

} // namespace flow::execution::detail

namespace flow::execution {
template <detail::resource_source S>
inline constexpr bool enable_sender<S> = true;
} // namespace flow::execution
