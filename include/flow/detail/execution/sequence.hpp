#pragma once

#include <flow/detail/execution/bounded-consume.hpp>

#include <atomic>
#include <concepts>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace flow::execution {

struct sequence_sender_tag {};
template <class S>
concept sequence_sender =
    std::derived_from<typename std::remove_cvref_t<S>::sequence_sender_concept,
                      sequence_sender_tag> &&
    std::move_constructible<std::remove_cvref_t<S>>;

namespace detail {
template <class A, class R>
concept acknowledgement =
    sender_in<A, consumption_env<env_of_t<R>>> &&
    (void_child_channels(
        completion_signatures_of_t<A, consumption_env<env_of_t<R>>>{}));

template <class R>
concept sequence_receiver =
    receiver_of<R, completion_signatures<set_value_t(), set_stopped_t()>>;
} // namespace detail

struct set_next_t {
  template <receiver R, sender S>
    requires requires(R &r, S &&s) {
      { r.set_next(std::forward<S>(s)) } -> detail::acknowledgement<R>;
    }
  decltype(auto) operator()(R &r, S &&s) const
      noexcept(noexcept(r.set_next(std::forward<S>(s)))) {
    return r.set_next(std::forward<S>(s));
  }
};
inline constexpr set_next_t set_next{};

struct subscribe_t {
  template <sequence_sender S, detail::sequence_receiver R>
    requires requires(S &&s, R &&r) {
      { std::forward<S>(s).subscribe(std::forward<R>(r)) } -> operation_state;
    }
  auto operator()(S &&s, R &&r) const {
    return std::forward<S>(s).subscribe(std::forward<R>(r));
  }
};
inline constexpr subscribe_t subscribe{};

namespace detail {
template <class S, class R>
using acknowledgement_t =
    decltype(execution::set_next(std::declval<R &>(), std::declval<S>()));

template <class S, class R> struct single_traits {
  using Ack = acknowledgement_t<S, R>;
  using E = env_of_t<R>;
  using Output = completion_signatures_of_t<Ack, consumption_env<E>>;
  using Errors = rebind_t<
      consumption_errors,
      typename concatenate<types<std::exception_ptr>,
                           gather_t<set_error_t, std::decay_t, Output>>::type>;
  using Receiver = consumption_receiver<std::monostate, E, Errors, false>;
};

template <class R, class... Errors>
consteval bool accepts_errors(consumption_errors<Errors...>) {
  return receiver_of<
      R, unique_signatures<set_error_t(consumption_error<Errors>)...>>;
}

template <class S, class R>
concept single_subscriber =
    requires { typename acknowledgement_t<S, R>; } &&
    sender_to<typename single_traits<S, R>::Ack,
              typename single_traits<S, R>::Receiver> &&
    (accepts_errors<R>(typename single_traits<S, R>::Errors{})) &&
    requires { typename consumption_registration<env_of_t<R>>; } &&
    std::is_nothrow_constructible_v<consumption_registration<env_of_t<R>>,
                                    const stop_token_of_t<env_of_t<R>> &,
                                    consumption_cancel>;

// A single offer has no pull factory, slot array or pump. Start and the
// acknowledgement each arrive once. Only the second may destroy the child.
// Retained controls must then retire before the receiver can be released.
template <class S, class R>
struct single_control
    : native::detail::child_control_lifetime<single_control<S, R>, false> {
  using T = single_traits<S, R>;
  using E = env_of_t<R>;
  using Entry = consumption_entry<std::monostate, E, typename T::Errors>;
  using Child = connect_result_t<typename T::Ack, typename T::Receiver>;
  R target;
  S item;
  inplace_stop_source stop;
  std::optional<consumption_registration<E>> registration;
  std::atomic_flag arrived{};
  consumption_event result{};
  Entry entry;
  native::detail::child_retirement holds{
      this,
      [](void *p) noexcept { static_cast<single_control *>(p)->finish(); }};
  std::optional<Child> child;

  single_control(S &&s, R &&r) : target(std::move(r)), item(std::move(s)) {
    this->register_retirement(native_poll_environment<R>{&target});
    entry.owner = this;
    entry.index = 0;
    entry.environment = [](Entry &e) noexcept -> consumption_env<E> {
      auto &self = *static_cast<single_control *>(e.owner);

      return {
          self.stop.get_token(), self.holds, {execution::get_env(self.target)}};
    };
    entry.publish = [](Entry &e, consumption_event event) noexcept {
      auto &self = *static_cast<single_control *>(e.owner);
      self.result = event;
      self.arrive();
    };
  }
  void arrive() noexcept {
    if (arrived.test_and_set(std::memory_order_acq_rel)) {
      child.reset();
      holds.release();
    }
  }
  void finish() noexcept {
    auto keep = this->pin();
    registration.reset();
    if (entry.failure)
      std::visit(
          [this](auto &e) noexcept {
            execution::set_error(std::move(target), std::move(e));
          },
          *entry.failure);
    else if (result == consumption_event::stopped || stop.stop_requested())
      execution::set_stopped(std::move(target));
    else
      execution::set_value(std::move(target));
  }
  void start() noexcept {
    const auto token = get_stop_token(execution::get_env(target));
    registration.emplace(
        token, consumption_cancel{this, [](void *p) noexcept {
                                    auto keep =
                                        static_cast<single_control *>(p)->pin();
                                    keep->stop.request_stop();
                                  }});
    if (!stop.stop_requested()) {
      try {
        child.emplace(emplace_operation{[&] {
          return execution::connect(
              execution::set_next(target, std::move(item)),
              typename T::Receiver{&entry});
        }});
      } catch (...) {
        entry.fail(consumption_phase::process_setup, std::current_exception());
        arrive();

        return;
      }
    }
    if (stop.stop_requested())
      entry.publish(entry, consumption_event::stopped);
    else
      execution::start(*child);

    arrive();
  }
};

template <class S> struct single_sequence {
  using sequence_sender_concept = sequence_sender_tag;
  S item;
  template <sequence_receiver R>
    requires single_subscriber<S, R>
  auto subscribe(R r) && {
    using Control = single_control<S, R>;

    auto allocator = consumption_allocator(r);

    return consumption_operation<Control>{std::allocate_shared<Control>(
        allocator, std::move(item), std::move(r))};
  }
};

template <class R> struct sequence_terminal {
  using receiver_concept = receiver_tag;
  R *target;
  decltype(auto) get_env() const noexcept {
    return execution::get_env(*target);
  }
  void set_value(consumption_report) && noexcept {
    execution::set_value(std::move(*target));
  }
  template <class E>
    requires std::invocable<set_error_t, R, E>
  void set_error(E &&error) && noexcept {
    execution::set_error(std::move(*target), std::forward<E>(error));
  }
  void set_stopped() && noexcept { execution::set_stopped(std::move(*target)); }
};

template <class Item, class R> struct offer_item {
  R *target;
  auto operator()(Item &value, std::size_t)
      -> acknowledgement_t<decltype(execution::just(std::declval<Item>())), R> {
    return execution::set_next(*target, execution::just(std::move(value)));
  }
};

template <class Item, class Next, class R>
using pull_work = consumption_sender<Item, Next, offer_item<Item, R>>;

template <class R> struct pull_credits {
  static constexpr std::size_t count(const R &) noexcept { return 1; }
};

template <class Item, class Next, class R> struct subscription {
  using operation_state_concept = operation_state_tag;
  R target;
  connect_result_t<pull_work<Item, Next, R>, sequence_terminal<R>> inner;
  subscription(Next &&next, R &&r)
      : target(std::move(r)),
        inner(execution::connect(
            execution::bounded_consume<Item>(std::move(next),
                                             offer_item<Item, R>{&target},
                                             pull_credits<R>::count(target)),
            sequence_terminal<R>{&target})) {}
  subscription(subscription &&) = delete;
  void start() & noexcept { execution::start(inner); }
};

template <class Item, class Next> struct pull_sequence {
  using sequence_sender_concept = sequence_sender_tag;
  Next next;
  template <sequence_receiver R>
    requires requires {
      typename acknowledgement_t<
          decltype(execution::just(std::declval<Item>())), R>;
    } && sender_to<pull_work<Item, Next, R>, sequence_terminal<R>>
  auto subscribe(R r) && {
    return subscription<Item, Next, R>(std::move(next), std::move(r));
  }
};

template <class F> struct value_map {
  F fn;
  template <sender S>
    requires requires(S &&s, F &f) {
      execution::then(std::forward<S>(s), F(f));
    }
  auto operator()(S &&s) {
    return execution::then(std::forward<S>(s), F(fn));
  }
};

template <class R, class F> struct mapped_receiver {
  using receiver_concept = receiver_tag;
  R destination;
  F function;
  decltype(auto) get_env() const noexcept {
    return execution::get_env(destination);
  }
  template <sender S>
    requires requires(R &r, S &&s, F &f) {
      execution::set_next(r, std::invoke(f, std::forward<S>(s)));
    }
  decltype(auto) set_next(S &&s) {
    return execution::set_next(destination,
                               std::invoke(function, std::forward<S>(s)));
  }
  void set_value() && noexcept { execution::set_value(std::move(destination)); }
  template <class E>
    requires std::invocable<set_error_t, R, E>
  void set_error(E &&e) && noexcept {
    execution::set_error(std::move(destination), std::forward<E>(e));
  }
  void set_stopped() && noexcept {
    execution::set_stopped(std::move(destination));
  }
};

template <class S, class F> struct mapped_sequence {
  using sequence_sender_concept = sequence_sender_tag;
  S source;
  F function;
  template <sequence_receiver R>
    requires std::invocable<subscribe_t, S, mapped_receiver<R, F>>
  auto subscribe(R r) && {
    return execution::subscribe(
        std::move(source),
        mapped_receiver<R, F>{std::move(r), std::move(function)});
  }
};
} // namespace detail

template <sender S> auto sequence_one(S item) {
  return detail::single_sequence<S>{std::move(item)};
}
template <detail::consumption_owner Item, class Next>
  requires std::move_constructible<Next> && sender<detail::pull_sender<Next>>
auto from_next(Next next) {
  return detail::pull_sequence<Item, Next>{std::move(next)};
}
template <detail::consumption_owner Item>
  requires(!std::same_as<Item, bool>)
auto iterate(std::vector<Item> items) {
  return from_next<Item>([v = std::move(items), i = std::size_t{}]() mutable {
    std::optional<Item> result;
    if (i != v.size())
      result.emplace(std::move(v[i++]));

    return execution::just(std::move(result));
  });
}
template <sequence_sender S, std::copy_constructible F>
  requires std::is_nothrow_move_constructible_v<F>
auto transform_each(S source, F f) {
  return detail::mapped_sequence<S, detail::value_map<F>>{std::move(source),
                                                          {std::move(f)}};
}

// Only sources exposing a pull factory can safely grant parallel credits.
template <class Item, class Next, class Process, class... Options>
  requires requires(Next next, Process process, Options... options) {
    execution::bounded_consume<Item>(std::move(next), std::move(process),
                                     std::move(options)...);
  }
auto bounded_consume(detail::pull_sequence<Item, Next> source, Process process,
                     Options... options) {
  return execution::bounded_consume<Item>(
      std::move(source.next), std::move(process), std::move(options)...);
}
} // namespace flow::execution
