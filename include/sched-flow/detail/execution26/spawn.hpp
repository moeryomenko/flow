#pragma once

#include <sched-flow/detail/execution26/scope.hpp>
#include <sched-flow/detail/execution26/transitions.hpp>

#include <atomic>
#include <concepts>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace sched_flow::execution26 {

struct spawn_future_t;

namespace detail {

template <class S, class E> consteval auto spawn_environment_type() {
  if constexpr (!std::invocable<get_allocator_t, E> &&
                std::invocable<get_allocator_t, env_of_t<S>>) {
    using Allocator = std::remove_cvref_t<decltype(get_allocator(
        get_env(std::declval<S>())))>;

    return std::type_identity<
        env<prop<get_allocator_t, Allocator>, std::remove_cvref_t<E>>>{};
  } else {
    return std::type_identity<E>{};
  }
}

template <class S, class E>
using spawn_environment_t =
    typename decltype(spawn_environment_type<S, E>())::type;

template <class Launch, class S, class E>
auto spawn_with_allocator(Launch launch, S &&source, E &&environment) {
  if constexpr (requires { get_allocator(environment); }) {
    auto allocator = get_allocator(environment);

    return launch(std::move(allocator), std::forward<S>(source),
                  std::forward<E>(environment));
  } else if constexpr (requires { get_allocator(get_env(source)); }) {
    auto allocator = get_allocator(get_env(source));
    auto composed =
        env(prop(get_allocator, allocator), std::forward<E>(environment));

    return launch(std::move(allocator), std::forward<S>(source),
                  std::move(composed));
  } else {
    return launch(std::allocator<std::byte>{}, std::forward<S>(source),
                  std::forward<E>(environment));
  }
}

struct detach_probe {
  using receiver_concept = receiver_tag;
  void set_value() && noexcept;
  void set_stopped() && noexcept;
};

template <class T, class S>
using wrapped_scope_sender =
    decltype(std::declval<T &>().wrap(std::declval<S>()));

template <class T, class S, class E>
concept detachable =
    requires(wrapped_scope_sender<T, S> &&source,
             spawn_environment_t<wrapped_scope_sender<T, S>, E> &&environment) {
      execution26::connect(
          write_env(std::forward<wrapped_scope_sender<T, S>>(source),
                    std::forward<decltype(environment)>(environment)),
          detach_probe{});
    };

template <class S, class A> class detached_scope_state {
  struct sink {
    using receiver_concept = receiver_tag;
    detached_scope_state *state;
    void set_value() && noexcept { state->retire(); }
    void set_stopped() && noexcept { state->retire(); }
  };

public:
  template <class Token>
  detached_scope_state(S &&source, Token &token)
      : child_(execution26::connect(std::forward<S>(source), sink{this})),
        association_(token.try_associate()) {}

  void launch(std::shared_ptr<detached_scope_state> self) noexcept {
    if (association_) {
      running_ = std::move(self);
      execution26::start(child_);
    }
  }

private:
  void retire() noexcept {
    auto association = std::move(association_);
    auto owner = std::move(running_);
    owner.reset();
  }

  std::shared_ptr<detached_scope_state> running_;
  connect_result_t<S, sink> child_;
  A association_;
};

template <class State> class future_reference {
public:
  future_reference() noexcept = default;
  explicit future_reference(State *state) noexcept : state_(state) {
    state_->retain();
  }
  static auto adopt(State *state) noexcept {
    future_reference owner;

    owner.state_ = state;

    return owner;
  }

  future_reference(future_reference &&other) noexcept
      : state_(std::exchange(other.state_, nullptr)) {}
  future_reference(const future_reference &) = delete;
  ~future_reference() {
    if (state_ != nullptr) {
      state_->release();
    }
  }

  State *get() const noexcept { return state_; }
  State *operator->() const noexcept { return state_; }
  explicit operator bool() const noexcept { return state_ != nullptr; }

private:
  State *state_ = nullptr;
};

template <class State, class Alloc, class... A>
auto allocate_future(const Alloc &allocator, A &&...args) {
  using Allocator =
      typename std::allocator_traits<Alloc>::template rebind_alloc<State>;

  using Traits = std::allocator_traits<Allocator>;

  Allocator storage(allocator);
  auto allocation = Traits::allocate(storage, 1);
  auto *state = std::to_address(allocation);
  try {
    Traits::construct(storage, state, storage, allocation,
                      std::forward<A>(args)...);
  } catch (...) {
    Traits::deallocate(storage, allocation, 1);
    throw;
  }

  return future_reference<State>::adopt(state);
}

template <class S, class E>
using future_child = decltype(write_env(
    make_sender<scope_stop_adaptor>(std::declval<inplace_stop_token>(),
                                    std::declval<S>()),
    std::declval<E>()));

template <class Sigs> struct future_signatures;
template <class... Sigs>
  requires(decay_capture_signature<Sigs>::possible && ...)
struct future_signatures<completion_signatures<Sigs...>> {
  using type = merge_signatures<
      completion_signatures<typename captured_completion<Sigs>::signature...>,
      completion_signatures<set_stopped_t()>,
      std::conditional_t<(captured_completion<Sigs>::nothrow && ...),
                         completion_signatures<>, exception_signature>>;
};

template <class S, class E>
concept storable_future = sender_in<future_child<S, E>, env<>> && requires {
  typename future_signatures<
      completion_signatures_of_t<future_child<S, E>, env<>>>::type;
};

template <class State> struct future_subscription {
  void *consumer = nullptr;
  void (*notify)(void *, State *) noexcept = nullptr;
};

template <class Alloc, class S, class E, class A> class scope_future_state {
  using Child = future_child<S, E>;
  using Sigs = completion_signatures_of_t<Child, env<>>;
  using Packets = typename transfer_packets<
      merge_signatures<Sigs, completion_signatures<set_stopped_t()>>>::type;
  using Allocator = typename std::allocator_traits<
      Alloc>::template rebind_alloc<scope_future_state>;
  using Traits = std::allocator_traits<Allocator>;
  using Subscription = future_subscription<scope_future_state>;

  struct sink {
    using receiver_concept = receiver_tag;
    scope_future_state *state;
    template <class... V> void set_value(V &&...values) && noexcept {
      state->complete(execution26::set_value, std::forward<V>(values)...);
    }
    template <class Error> void set_error(Error &&error) && noexcept {
      state->complete(execution26::set_error, std::forward<Error>(error));
    }
    void set_stopped() && noexcept {
      state->complete(execution26::set_stopped);
    }
  };

public:
  using signatures = typename future_signatures<Sigs>::type;

  template <class Token>
  scope_future_state(Allocator allocator, typename Traits::pointer allocation,
                     S &&source, E &&environment, Token &token)
      : allocator_(std::move(allocator)), allocation_(allocation),
        child_(execution26::connect(
            write_env(make_sender<scope_stop_adaptor>(stop_.get_token(),
                                                      std::forward<S>(source)),
                      std::forward<E>(environment)),
            sink{this})),
        association_(token.try_associate()) {}

  void retain() noexcept {
    references_.fetch_add(1, std::memory_order_relaxed);
  }
  void release() noexcept {
    if (references_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      auto association = std::move(association_);
      auto allocator = std::move(allocator_);
      auto allocation = allocation_;
      Traits::destroy(allocator, this);
      Traits::deallocate(allocator, allocation, 1);
    }
  }

  void launch() noexcept {
    retain();
    if (association_) {
      execution26::start(child_);
    } else {
      complete(execution26::set_stopped);
    }
  }

  void abandon() noexcept {
    {
      const std::lock_guard lock(mutex_);
      if (completed_) {
        return;
      }
    }

    stop_.request_stop();
  }

  void cancel() noexcept {
    stop_.request_stop();

    Subscription waiter;
    {
      const std::lock_guard lock(mutex_);
      if (!completed_) {
        cancelled_ = true;
        waiter = std::exchange(waiter_, {});
      }
    }
    if (waiter.notify != nullptr) {
      waiter.notify(waiter.consumer, nullptr);
    }
  }

  void consume(Subscription waiter) noexcept {
    bool ready;
    {
      const std::lock_guard lock(mutex_);

      ready = completed_;
      if (!ready && !cancelled_) {
        waiter_ = waiter;
        return;
      }
    }

    waiter.notify(waiter.consumer, ready ? this : nullptr);
  }

  template <class F> void visit_result(F &&function) noexcept {
    std::visit(
        [&](auto &packet) noexcept {
          if constexpr (!std::same_as<std::remove_cvref_t<decltype(packet)>,
                                      std::monostate>) {
            std::apply(
                [&](auto channel, auto &...values) noexcept {
                  function(channel, std::move(values)...);
                },
                packet);
          }
        },
        result_);
  }

private:
  template <class Channel, class... V>
  void complete(Channel channel, V &&...values) noexcept {
    auto running = future_reference<scope_future_state>::adopt(this);

    using Packet = std::tuple<Channel, std::decay_t<V>...>;
    if constexpr ((std::is_nothrow_constructible_v<std::decay_t<V>, V> &&
                   ...)) {
      result_.template emplace<Packet>(channel, std::forward<V>(values)...);
    } else {
      try {
        result_.template emplace<Packet>(channel, std::forward<V>(values)...);
      } catch (...) {
        result_.template emplace<std::tuple<set_error_t, std::exception_ptr>>(
            execution26::set_error, std::current_exception());
      }
    }

    Subscription waiter;
    {
      const std::lock_guard lock(mutex_);
      completed_ = true;
      waiter = std::exchange(waiter_, {});
    }
    if (waiter.notify != nullptr) {
      waiter.notify(waiter.consumer, this);
    }
  }

  [[no_unique_address]] Allocator allocator_;
  typename Traits::pointer allocation_;
  std::atomic<unsigned> references_{1};
  std::mutex mutex_;
  Subscription waiter_;
  bool completed_ = false;
  bool cancelled_ = false;
  inplace_stop_source stop_;
  Packets result_;
  connect_result_t<Child, sink> child_;
  A association_;
};

template <class State> struct cancel_future {
  State *state;
  void operator()() const noexcept {
    auto guard = future_reference<State>(state);
    guard->cancel();
  }
};

template <class State, class E>
using future_callback =
    stop_callback_for_t<stop_token_of_t<E>, cancel_future<State>>;

template <class State, class E>
concept future_stop_environment = requires {
  requires std::constructible_from<future_callback<State, E>,
                                   decltype(get_stop_token(std::declval<E>())),
                                   cancel_future<State>>;
};

template <class State, class E>
inline constexpr bool nothrow_future_callback =
    std::is_nothrow_constructible_v<future_callback<State, E>,
                                    decltype(get_stop_token(std::declval<E>())),
                                    cancel_future<State>>;

template <class State, class R> class scope_future_operation {
  using E = env_of_t<R>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  scope_future_operation(
      future_reference<State> &&state,
      Receiver
          &&receiver) noexcept(std::is_nothrow_constructible_v<R, Receiver>)
      : receiver_(std::forward<Receiver>(receiver)), state_(std::move(state)) {}

  scope_future_operation(scope_future_operation &&) = delete;
  ~scope_future_operation() {
    if (state_) {
      state_->abandon();
    }
  }

  void start() & noexcept {
    auto *state = state_.get();
    if (state == nullptr) {
      finish(execution26::set_stopped);
      return;
    }
    if constexpr (nothrow_future_callback<State, E>) {
      callback_.emplace(get_stop_token(get_env(receiver_)),
                        cancel_future<State>{state});
    } else {
      try {
        callback_.emplace(get_stop_token(get_env(receiver_)),
                          cancel_future<State>{state});
      } catch (...) {
        state->abandon();
        finish(execution26::set_error, std::current_exception());

        return;
      }
    }

    auto starting = future_reference<State>(state);
    state->consume(
        {this, [](void *context, State *ready) noexcept {
           auto &self = *static_cast<scope_future_operation *>(context);
           if (ready != nullptr) {
             ready->visit_result([&](auto channel, auto &&...values) noexcept {
               self.finish(channel, std::forward<decltype(values)>(values)...);
             });
           } else {
             self.finish(execution26::set_stopped);
           }
         }});
  }

private:
  template <class Channel, class... V>
  void finish(Channel channel, V &&...values) noexcept {
    auto state = std::move(state_);
    callback_.reset();
    channel(std::move(receiver_), std::forward<V>(values)...);
  }

  [[no_unique_address]] R receiver_;
  future_reference<State> state_;
  std::optional<future_callback<State, E>> callback_;
};

template <class State> class scope_future_sender {
public:
  using sender_concept = sender_tag;
  using expression_tag = spawn_future_t;

  explicit scope_future_sender(future_reference<State> state) noexcept
      : state_(std::move(state)) {}
  scope_future_sender(scope_future_sender &&) = default;
  ~scope_future_sender() {
    if (state_) {
      state_->abandon();
    }
  }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (!(future_stop_environment<State, E> && ...)) {
      throw invalid_signatures{};
      return completion_signatures<>{};
    } else if constexpr (sizeof...(E) == 0 ||
                         !(nothrow_future_callback<State, E> && ...)) {
      return merge_signatures<typename State::signatures,
                              exception_signature>{};
    } else {
      return typename State::signatures{};
    }
  }

  template <receiver R>
    requires future_stop_environment<State, env_of_t<R>>
  auto connect(R &&receiver) && noexcept(
      std::is_nothrow_constructible_v<std::remove_cvref_t<R>, R>) {
    return scope_future_operation<State, std::remove_cvref_t<R>>{
        std::move(state_), std::forward<R>(receiver)};
  }

private:
  future_reference<State> state_;
};

} // namespace detail

struct spawn_t {
  template <sender S, scope_token T, detail::queryable E = env<>>
    requires detail::detachable<T, S, E>
  void operator()(S &&source, T token, E &&environment = E{}) const {
    detail::spawn_with_allocator(
        [&]<class Alloc, class Wrapped, class Environment>(
            Alloc allocator, Wrapped &&wrapped, Environment &&local) {
          using Child = decltype(write_env(std::forward<Wrapped>(wrapped),
                                           std::forward<Environment>(local)));

          using State =
              detail::detached_scope_state<Child,
                                           decltype(token.try_associate())>;

          auto state = std::allocate_shared<State>(
              allocator,
              write_env(std::forward<Wrapped>(wrapped),
                        std::forward<Environment>(local)),
              token);
          auto *active = state.get();
          active->launch(std::move(state));
        },
        token.wrap(std::forward<S>(source)), std::forward<E>(environment));
  }
};

struct spawn_future_t {
  template <sender S, scope_token T, detail::queryable E = env<>>
    requires detail::storable_future<
        detail::wrapped_scope_sender<T, S>,
        detail::spawn_environment_t<detail::wrapped_scope_sender<T, S>, E>>
  auto operator()(S &&source, T token, E &&environment = E{}) const {
    return detail::spawn_with_allocator(
        [&]<class Alloc, class Wrapped, class Environment>(
            Alloc allocator, Wrapped &&wrapped, Environment &&local) {
          using State =
              detail::scope_future_state<Alloc, Wrapped, Environment,
                                         decltype(token.try_associate())>;

          auto state = detail::allocate_future<State>(
              allocator, std::forward<Wrapped>(wrapped),
              std::forward<Environment>(local), token);
          state->launch();

          return detail::scope_future_sender<State>(std::move(state));
        },
        token.wrap(std::forward<S>(source)), std::forward<E>(environment));
  }
};

inline constexpr spawn_t spawn{};
inline constexpr spawn_future_t spawn_future{};

} // namespace sched_flow::execution26
