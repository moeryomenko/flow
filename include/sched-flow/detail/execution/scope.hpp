#pragma once

#include <sched-flow/detail/execution/let.hpp>
#include <sched-flow/detail/hosted-work.hpp>

#include <atomic>
#include <concepts>
#include <cstddef>
#include <exception>
#include <limits>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

namespace flow::execution {

template <class A>
concept scope_association =
    std::movable<A> && std::is_nothrow_move_constructible_v<A> &&
    std::is_nothrow_move_assignable_v<A> && std::default_initializable<A> &&
    requires(const A association) {
      { static_cast<bool>(association) } noexcept;
      { association.try_associate() } -> std::same_as<A>;
    };

template <class T>
concept scope_token = std::copyable<T> && requires(const T token) {
  { token.try_associate() } -> scope_association;
  { token.wrap(just()) } -> sender_in<env<>>;
};

namespace detail {

using ::sched_flow::native_detail::detail::hosted_work;

class scope_counter {
public:
  static constexpr std::size_t max_associations =
      std::numeric_limits<std::size_t>::max();

  ~scope_counter() {
    if ((used_ && !joined_) || joining_ || stop_requests_ != 0) {
      std::terminate();
    }
  }

  bool acquire() noexcept {
    const std::lock_guard lock(mutex_);

    if (closed_ || joined_ || count_ == max_associations) {
      return false;
    }

    ++count_;
    used_ = true;

    return true;
  }

  void release() noexcept {
    hosted_work *ready;
    {
      const std::lock_guard lock(mutex_);

      --count_;
      ready = retire_waiters();
    }

    deliver(ready);
  }

  void close() noexcept {
    const std::lock_guard lock(mutex_);

    closed_ = true;
  }

  bool begin_join(hosted_work &waiter) noexcept {
    const std::lock_guard lock(mutex_);

    if (joined_ || (count_ == 0 && stop_requests_ == 0)) {
      joined_ = true;
      return true;
    }

    joining_ = true;
    waiter.next = std::exchange(waiters_, &waiter);

    return false;
  }

  void begin_stop() noexcept {
    const std::lock_guard lock(mutex_);

    ++stop_requests_;
  }

  void end_stop() noexcept {
    hosted_work *ready;
    {
      const std::lock_guard lock(mutex_);

      --stop_requests_;
      ready = retire_waiters();
    }

    deliver(ready);
  }

private:
  hosted_work *retire_waiters() noexcept {
    if (count_ != 0 || stop_requests_ != 0 || !joining_) {
      return nullptr;
    }

    joining_ = false;
    joined_ = true;

    return std::exchange(waiters_, nullptr);
  }

  static void deliver(hosted_work *ready) noexcept {
    while (ready != nullptr) {
      auto *current = ready;
      ready = current->next;
      current->execute(*current);
    }
  }

  std::mutex mutex_;
  std::size_t count_ = 0;
  std::size_t stop_requests_ = 0;
  hosted_work *waiters_ = nullptr;
  bool used_ = false;
  bool closed_ = false;
  bool joining_ = false;
  bool joined_ = false;
};

class scope_lease {
public:
  scope_lease() noexcept = default;
  explicit scope_lease(scope_counter *counter) noexcept
      : counter_(counter != nullptr && counter->acquire() ? counter : nullptr) {
  }
  scope_lease(scope_lease &&other) noexcept
      : counter_(std::exchange(other.counter_, nullptr)) {}
  scope_lease &operator=(scope_lease &&other) noexcept {
    if (this != &other) {
      auto *previous =
          std::exchange(counter_, std::exchange(other.counter_, nullptr));
      if (previous != nullptr) {
        previous->release();
      }
    }

    return *this;
  }
  ~scope_lease() {
    if (counter_ != nullptr) {
      counter_->release();
    }
  }

  explicit operator bool() const noexcept { return counter_ != nullptr; }
  scope_lease try_associate() const noexcept { return scope_lease(counter_); }

private:
  scope_counter *counter_ = nullptr;
};

template <class E>
concept has_scope_join_scheduler = requires(const E &environment) {
  schedule(get_start_scheduler(environment));
};

template <class E>
using scope_join_sender_t =
    decltype(schedule(get_start_scheduler(std::declval<const E &>())));

template <class R> class scope_join_operation : private hosted_work {
  using Source = scope_join_sender_t<env_of_t<R>>;
  struct delivery_receiver {
    using receiver_concept = receiver_tag;
    R *receiver;
    decltype(auto) get_env() const noexcept {
      return execution::get_env(*receiver);
    }
    void set_value() && noexcept { execution::set_value(std::move(*receiver)); }
    template <class Error> void set_error(Error &&error) && noexcept {
      execution::set_error(std::move(*receiver), std::forward<Error>(error));
    }
    void set_stopped() && noexcept {
      execution::set_stopped(std::move(*receiver));
    }
  };

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  scope_join_operation(scope_counter *counter, Receiver &&receiver) noexcept(
      std::is_nothrow_constructible_v<R, Receiver> &&
      noexcept(execution::connect(
          schedule(get_start_scheduler(get_env(std::declval<const R &>()))),
          delivery_receiver{nullptr})))
      : hosted_work{[](hosted_work &work) noexcept {
          execution::start(static_cast<scope_join_operation &>(work).delivery_);
        }},
        counter_(counter), receiver_(std::forward<Receiver>(receiver)),
        delivery_(execution::connect(
            schedule(get_start_scheduler(get_env(receiver_))),
            delivery_receiver{&receiver_})) {}

  scope_join_operation(scope_join_operation &&) = delete;

  void start() & noexcept {
    if (counter_->begin_join(*this)) {
      execution::set_value(std::move(receiver_));
    }
  }

private:
  scope_counter *counter_;
  [[no_unique_address]] R receiver_;
  connect_result_t<Source, delivery_receiver> delivery_;
};

struct scope_join_sender {
  using sender_concept = sender_tag;
  scope_counter *counter;

  template <class Self> static consteval auto get_completion_signatures() {
    return dependent_signatures{};
  }

  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    if constexpr (has_scope_join_scheduler<E>) {
      return map_signatures(
          [](auto child) {
            return merge_signatures<completion_signatures<set_value_t()>,
                                    decltype(child)>{};
          },
          discover_signatures<scope_join_sender_t<E>, E>());
    } else {
      return unavailable_signatures{};
    }
  }

  template <receiver R>
    requires has_scope_join_scheduler<env_of_t<R>>
  auto connect(R &&receiver) const
      noexcept(noexcept(scope_join_operation<std::remove_cvref_t<R>>{
          counter, std::forward<R>(receiver)})) {
    return scope_join_operation<std::remove_cvref_t<R>>{
        counter, std::forward<R>(receiver)};
  }
};

template <class T> struct scope_stop_token {
  inplace_stop_token scope;
  T receiver;

  bool operator==(const scope_stop_token &) const noexcept = default;
  bool stop_requested() const noexcept {
    return scope.stop_requested() || receiver.stop_requested();
  }
  bool stop_possible() const noexcept {
    return scope.stop_possible() || receiver.stop_possible();
  }

  template <class Fn> class callback_type {
    struct notify {
      callback_type *self;

      void operator()() const noexcept {
        if (!self->called_.exchange(true, std::memory_order_relaxed)) {
          std::invoke(std::forward<Fn>(self->function_));
        }
      }
    };

    using ReceiverCallback = stop_callback_for_t<T, notify>;

  public:
    template <class Init>
      requires std::constructible_from<Fn, Init> &&
                   std::constructible_from<ReceiverCallback, T, notify>
    explicit callback_type(scope_stop_token token, Init &&init) noexcept(
        std::is_nothrow_constructible_v<Fn, Init> &&
        std::is_nothrow_constructible_v<ReceiverCallback, T, notify>)
        : function_(std::forward<Init>(init)),
          scope_(token.scope, notify{this}),
          receiver_(std::move(token.receiver), notify{this}) {}

  private:
    Fn function_;
    std::atomic<bool> called_{false};
    inplace_stop_callback<notify> scope_;
    ReceiverCallback receiver_;
  };
};

template <class E>
using fused_stop_token_t =
    std::conditional_t<unstoppable_token<stop_token_of_t<E>>,
                       inplace_stop_token,
                       scope_stop_token<stop_token_of_t<E>>>;

template <class E>
using scope_environment = env<prop<get_stop_token_t, fused_stop_token_t<E>>,
                              forwarded_environment<E>>;

struct scope_completion_environment {
  inplace_stop_token scope;

  template <class E>
    requires requires { typename stop_token_of_t<E>; }
  auto project_completion_environment(E &&environment) const noexcept
      -> scope_environment<E &&> {
    using Token = fused_stop_token_t<E>;

    using Property = prop<get_stop_token_t, Token>;
    if constexpr (unstoppable_token<stop_token_of_t<E>>) {
      return scope_environment<E &&>{
          Property{get_stop_token, scope},
          forwarded_environment<E &&>{std::forward<E>(environment)}};
    } else {
      return scope_environment<E &&>{
          Property{get_stop_token, Token{scope, get_stop_token(environment)}},
          forwarded_environment<E &&>{std::forward<E>(environment)}};
    }
  }
};

struct scope_stop_policy : forwarding_policy {
  template <class R>
  static auto
  child_env(const unary_context<R, inplace_stop_token> &state) noexcept {
    using E = env_of_t<R>;

    using Property = prop<get_stop_token_t, fused_stop_token_t<E>>;

    auto property = [&] {
      if constexpr (unstoppable_token<stop_token_of_t<E>>) {
        return Property(get_stop_token, state.data);
      } else {
        return Property(
            get_stop_token,
            fused_stop_token_t<E>{state.data,
                                  get_stop_token(get_env(state.receiver))});
      }
    }();

    return env<Property, forwarded_environment<E>>{
        std::move(property), forwarded_environment<E>{get_env(state.receiver)}};
  }
};

struct scope_stop_adaptor {
  template <class Self> static auto get_attrs(const Self &self) noexcept {
    using Env = decltype(get_env(self.template get<1>()));

    return projected_completion_attrs<Env, scope_completion_environment>{
        {get_env(self.template get<1>())}, {self.template get<0>()}};
  }

  template <class Self, class... E> static consteval auto signatures() {
    return discover_signatures<expression_child_t<Self>,
                               scope_environment<E>...>();
  }

  template <class Self, receiver R>
  static auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(connect_unary<scope_stop_policy>(std::forward<Self>(self),
                                                std::forward<R>(receiver)))) {
    return connect_unary<scope_stop_policy>(std::forward<Self>(self),
                                            std::forward<R>(receiver));
  }
};

} // namespace detail

class simple_counting_scope {
public:
  class token {
  public:
    template <sender S> constexpr S &&wrap(S &&source) const noexcept {
      return std::forward<S>(source);
    }
    auto try_associate() const noexcept {
      return detail::scope_lease(counter_);
    }

  private:
    friend class simple_counting_scope;
    explicit token(detail::scope_counter *counter) noexcept
        : counter_(counter) {}
    detail::scope_counter *counter_;
  };

  static constexpr std::size_t max_associations =
      detail::scope_counter::max_associations;
  simple_counting_scope() noexcept = default;
  simple_counting_scope(simple_counting_scope &&) = delete;

  token get_token() noexcept { return token(&counter_); }
  void close() noexcept { counter_.close(); }
  auto join() noexcept { return detail::scope_join_sender{&counter_}; }

private:
  detail::scope_counter counter_;
};

class counting_scope {
public:
  class token {
  public:
    template <sender S>
    auto wrap(S &&source) const
        noexcept(std::is_nothrow_constructible_v<std::remove_cvref_t<S>, S>) {
      return detail::make_sender<detail::scope_stop_adaptor>(
          stop_, std::forward<S>(source));
    }
    auto try_associate() const noexcept {
      return detail::scope_lease(counter_);
    }

  private:
    friend class counting_scope;
    token(detail::scope_counter *counter, inplace_stop_token stop) noexcept
        : counter_(counter), stop_(stop) {}
    detail::scope_counter *counter_;
    inplace_stop_token stop_;
  };

  static constexpr std::size_t max_associations =
      detail::scope_counter::max_associations;
  counting_scope() noexcept = default;
  counting_scope(counting_scope &&) = delete;

  token get_token() noexcept { return token(&counter_, stop_.get_token()); }
  void close() noexcept { counter_.close(); }
  auto join() noexcept { return detail::scope_join_sender{&counter_}; }
  void request_stop() noexcept {
    counter_.begin_stop();
    stop_.request_stop();
    counter_.end_stop();
  }

private:
  inplace_stop_source stop_;
  detail::scope_counter counter_;
};

struct associate_t;

namespace detail {

template <class S, class A, class R> class associated_operation {
public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver>
  associated_operation(
      A &&association, std::optional<S> &source,
      Receiver
          &&receiver) noexcept(std::is_nothrow_constructible_v<R, Receiver> &&
                               noexcept(execution::connect(std::declval<S>(),
                                                           std::declval<R>())))
      : receiver_(std::forward<Receiver>(receiver)),
        association_(std::move(association)) {
    if (association_) {
      struct source_guard {
        std::optional<S> &source;
        ~source_guard() { source.reset(); }
      } clear{source};
      operation_.emplace(emplace_operation{[&]() -> connect_result_t<S, R> {
        return execution::connect(std::move(*source), std::move(receiver_));
      }});
    }
  }

  associated_operation(associated_operation &&) = delete;

  void start() & noexcept {
    if (operation_) {
      execution::start(*operation_);
    } else {
      execution::set_stopped(std::move(receiver_));
    }
  }

private:
  [[no_unique_address]] R receiver_;
  A association_;
  std::optional<connect_result_t<S, R>> operation_;
};

template <class S, class A> class associated_sender {
public:
  using sender_concept = sender_tag;
  using expression_tag = associate_t;

  template <class Source, class Token>
  associated_sender(Source &&source, Token token)
      : source_(std::in_place, token.wrap(std::forward<Source>(source))),
        association_(token.try_associate()) {
    if (!association_) {
      source_.reset();
    }
  }

  associated_sender(associated_sender &&other) noexcept(
      std::is_nothrow_move_constructible_v<S>)
      : source_(std::move(other.source_)),
        association_(std::move(other.association_)) {
    other.source_.reset();
  }

  associated_sender(const associated_sender &other) noexcept(
      std::is_nothrow_copy_constructible_v<S> &&
      noexcept(other.association_.try_associate()))
    requires std::copy_constructible<S>
      : association_(other.association_.try_associate()) {
    if (association_) {
      source_.emplace(*other.source_);
    }
  }

  ~associated_sender() { source_.reset(); }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return map_signatures(
        [](auto child) {
          return merge_signatures<decltype(child),
                                  completion_signatures<set_stopped_t()>>{};
        },
        discover_signatures<S, E...>());
  }

  template <receiver R>
    requires requires { typename connect_result_t<S, std::remove_cvref_t<R>>; }
  auto connect(R &&receiver) && noexcept(
      noexcept(associated_operation<S, A, std::remove_cvref_t<R>>{
          std::move(association_), source_, std::forward<R>(receiver)})) {
    return associated_operation<S, A, std::remove_cvref_t<R>>{
        std::move(association_), source_, std::forward<R>(receiver)};
  }

  template <receiver R>
    requires std::copy_constructible<S> &&
             requires { typename connect_result_t<S, std::remove_cvref_t<R>>; }
  auto connect(R &&receiver) const & noexcept(
      noexcept(associated_sender(*this)) &&
      noexcept(std::declval<associated_sender>().connect(
          std::forward<R>(receiver)))) {
    auto copy = *this;
    return std::move(copy).connect(std::forward<R>(receiver));
  }

private:
  std::optional<S> source_;
  A association_;
};

} // namespace detail

struct associate_t {
  template <sender S, scope_token T>
  auto operator()(S &&source, T token) const {
    using Wrapped =
        std::remove_cvref_t<decltype(token.wrap(std::forward<S>(source)))>;

    using Association = decltype(token.try_associate());

    return detail::associated_sender<Wrapped, Association>(
        std::forward<S>(source), token);
  }

  template <scope_token T> constexpr auto operator()(T token) const {
    return detail::bind_adaptor<associate_t>(std::move(token));
  }
};

inline constexpr associate_t associate{};

} // namespace flow::execution
