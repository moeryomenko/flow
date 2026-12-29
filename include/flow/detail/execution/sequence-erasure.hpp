#pragma once

#include <flow/detail/execution/sequence-composition.hpp>
#include <functional>
#include <memory>
#include <tuple>

namespace flow::execution {
// An explicit list of owned, nonthrowing query results. The copied
// environment is independent of the lifetime of get_env's return value.
template <class... Properties> class sequence_env;

template <class... Q, class... V>
  requires(detail::consumption_owner<V> && ...) &&
          (std::is_nothrow_copy_constructible_v<V> && ...)
class sequence_env<prop<Q, V>...> : public env<prop<Q, V>...> {
public:
  template <class E>
    requires(std::is_nothrow_move_constructible_v<Q> && ...) &&
            (std::is_nothrow_copy_constructible_v<Q> && ...) &&
            (requires(const E &e) {
              { V(e.query(Q{})) } noexcept;
            } && ...)
  explicit sequence_env(const E &e) noexcept
      : env<prop<Q, V>...>(prop<Q, V>{Q{}, V(e.query(Q{}))}...) {}
};

namespace detail {
template <class E, class Actual>
inline constexpr bool erased_environment = std::same_as<E, Actual>;
template <class... P, class Actual>
inline constexpr bool erased_environment<sequence_env<P...>, Actual> =
    std::is_nothrow_constructible_v<sequence_env<P...>, const Actual &>;

struct erased_subscription {
  using operation_state_concept = operation_state_tag;
  std::shared_ptr<void> owner;
  void (*begin)(void *) noexcept;
  void start() & noexcept {
    auto keep = owner;
    begin(keep.get());
  }
};

// A closure contains either a small source or one shared allocation.
// The allocator used for a large model must not be bypassed by the thunk.
template <class Endpoint> class subscription_factory {
  static constexpr auto capacity = sizeof(std::shared_ptr<void>);
  alignas(std::max_align_t) std::byte bytes_[capacity];
  struct table {
    void (*destroy)(void *) noexcept;
    void (*move)(void *, void *) noexcept;
    erased_subscription (*call)(void *, Endpoint);
  };
  const table *dispatch_{};
  void clear() noexcept {
    if (dispatch_)
      std::exchange(dispatch_, nullptr)->destroy(bytes_);
  }

public:
  subscription_factory() = default;
  ~subscription_factory() { clear(); }
  subscription_factory(subscription_factory &&other) noexcept {
    *this = std::move(other);
  }
  subscription_factory &operator=(subscription_factory &&other) noexcept {
    if (this != &other) {
      clear();
      dispatch_ = std::exchange(other.dispatch_, nullptr);
      if (dispatch_)
        dispatch_->move(bytes_, other.bytes_);
    }

    return *this;
  }
  template <class F>
    requires(!std::same_as<F, subscription_factory>)
  subscription_factory(F f) noexcept {
    static_assert(sizeof(F) <= capacity &&
                  alignof(F) <= alignof(std::max_align_t) &&
                  std::is_nothrow_move_constructible_v<F>);

    static constexpr table functions{
        [](void *p) noexcept { std::destroy_at(static_cast<F *>(p)); },
        [](void *target, void *source) noexcept {
          auto *old = static_cast<F *>(source);
          std::construct_at(static_cast<F *>(target), std::move(*old));
          std::destroy_at(old);
        },
        [](void *p, Endpoint r) {
          return (*static_cast<F *>(p))(std::move(r));
        }};
    std::construct_at(reinterpret_cast<F *>(bytes_), std::move(f));
    dispatch_ = &functions;
  }
  explicit operator bool() const noexcept { return dispatch_ != nullptr; }
  erased_subscription operator()(Endpoint r) {
    if (!dispatch_)
      throw std::bad_function_call();

    return dispatch_->call(bytes_, std::move(r));
  }
};

template <class R, class F>
erased_subscription keep_subscription(R &receiver, F factory) {
  using T = std::invoke_result_t<F>;

  auto state = std::allocate_shared<T>(consumption_allocator(receiver),
                                       emplace_operation{std::move(factory)});

  return {std::move(state),
          [](void *p) noexcept { execution::start(*static_cast<T *>(p)); }};
}

template <class E, class Errors> struct erased_terminal;
template <class E, class... Errors>
struct erased_terminal<E, types<Errors...>> {
  using receiver_concept = receiver_tag;
  void *object;
  E (*environment)(void *) noexcept;
  void (*success)(void *) noexcept;
  void (*cancelled)(void *) noexcept;
  template <class T> using error_fn = void (*)(void *, T &&) noexcept;
  std::tuple<error_fn<Errors>...> failures;

  // Exclude copy/move candidates before receiver checks move construction.
  template <class R>
    requires(!std::same_as<std::remove_cvref_t<R>, erased_terminal>) &&
                receiver<R>
  explicit erased_terminal(R &r) noexcept
      : object(&r), environment([](void *p) noexcept -> E {
          return E(execution::get_env(*static_cast<R *>(p)));
        }),
        success([](void *p) noexcept {
          execution::set_value(std::move(*static_cast<R *>(p)));
        }),
        cancelled([](void *p) noexcept {
          execution::set_stopped(std::move(*static_cast<R *>(p)));
        }),
        failures{+[](void *p, Errors &&error) noexcept {
          execution::set_error(std::move(*static_cast<R *>(p)),
                               std::move(error));
        }...} {}
  E get_env() const noexcept { return environment(object); }
  void set_value() && noexcept { success(object); }
  void set_stopped() && noexcept { cancelled(object); }
  template <class T>
    requires(std::same_as<T, Errors> || ...)
  void set_error(T &&error) && noexcept {
    std::get<error_fn<T>>(failures)(object, std::move(error));
  }
};

template <class R, class Endpoint> struct erased_child {
  using operation_state_concept = operation_state_tag;
  R receiver;
  erased_subscription inner;
  erased_child(R &&r, auto &&make)
      : receiver(std::move(r)), inner(make(Endpoint(receiver))) {}
  erased_child(erased_child &&) = delete;
  void start() & noexcept { execution::start(inner); }
};

template <class E, class... Errors> struct erased_ack {
  using sender_concept = sender_tag;
  using endpoint = erased_terminal<consumption_env<E>, types<Errors...>>;
  using signatures = completion_signatures<set_value_t(), set_stopped_t(),
                                           set_error_t(Errors)...>;
  subscription_factory<endpoint> make;
  template <class Self, class Env>
    requires std::same_as<Env, consumption_env<E>>
  static consteval auto get_completion_signatures() {
    return signatures{};
  }
  template <receiver R>
    requires receiver_of<R, signatures> &&
             std::same_as<env_of_t<R>, consumption_env<E>>
  auto connect(R r) && {
    return erased_child<R, endpoint>(std::move(r), make);
  }
};

template <class E, class List, class Errors> struct erased_offers;
template <class E, class... I, class... Errors>
struct erased_offers<E, item_types<I...>, types<Errors...>>
    : erased_terminal<
          E, typename unique_types<types<consumption_error<std::exception_ptr>>,
                                   consumption_error<Errors>...>::type> {
  using base = erased_terminal<
      E, typename unique_types<types<consumption_error<std::exception_ptr>>,
                               consumption_error<Errors>...>::type>;
  using ack = erased_ack<E, Errors...>;
  template <class Item> using offer_fn = ack (*)(void *, Item &&);
  std::tuple<offer_fn<I>...> offers;

  template <class R>
    requires(!std::same_as<std::remove_cvref_t<R>, erased_offers>)
  explicit erased_offers(R &r) : base(r), offers{&offer<R, I>...} {}
  template <class R, class Item> static ack offer(void *p, Item &&item) {
    auto &r = *static_cast<R *>(p);
    auto a = execution::set_next(r, std::move(item));
    auto owner = std::allocate_shared<decltype(a)>(consumption_allocator(r),
                                                   std::move(a));

    return ack{[owner = std::move(owner)](typename ack::endpoint target) {
      return keep_subscription(target, [&] {
        return execution::connect(std::move(*owner), std::move(target));
      });
    }};
  }
  template <class Item>
    requires(std::same_as<Item, I> || ...)
  ack set_next(Item &&item) {
    return std::get<offer_fn<Item>>(offers)(this->object, std::move(item));
  }
};
} // namespace detail

// The environment is part of the erased protocol. No query table may
// silently discard an allocator, a stop token or a scheduler.
template <class Items, class Terminals, class E = env<>> class any_sequence_of;
template <class... I, class... Errors, class E>
class any_sequence_of<
    item_types<I...>,
    completion_signatures<set_value_t(), set_stopped_t(),
                          set_error_t(consumption_error<Errors>)...>,
    E> {
  using endpoint = detail::erased_offers<
      E, item_types<I...>,
      typename detail::unique_types<detail::types<std::exception_ptr>,
                                    Errors...>::type>;
  detail::subscription_factory<endpoint> make_;
  template <class S> static auto bind(S source, endpoint target) {
    return detail::keep_subscription(target, [&] {
      return execution::subscribe(std::move(source), std::move(target));
    });
  }

public:
  using sequence_sender_concept = sequence_sender_tag;
  template <class Env>
    requires detail::erased_environment<E, Env>
  using item_types_for = item_types<I...>;
  template <class S, class Alloc = std::allocator<std::byte>>
    requires(!std::same_as<S, any_sequence_of>) &&
            sequence_sender_to<S, endpoint>
  explicit any_sequence_of(S source, Alloc allocator = {}) {
    if constexpr (sizeof(S) <= sizeof(void *) &&
                  alignof(S) <= alignof(void *) &&
                  std::is_nothrow_move_constructible_v<S>)
      make_ = [s = std::move(source)](endpoint target) mutable {
        return bind(std::move(s), std::move(target));
      };
    else
      make_ = [s = std::allocate_shared<S>(allocator, std::move(source))](
                  endpoint target) mutable {
        return bind(std::move(*s), std::move(target));
      };
  }
  template <detail::sequence_receiver R>
    requires detail::erased_environment<E, env_of_t<R>> &&
             detail::receiver_of<
                 R, completion_signatures<
                        set_error_t(consumption_error<std::exception_ptr>),
                        set_error_t(consumption_error<Errors>)...>> &&
             sequence_receiver_of<R, item_types<I...>> &&
             (detail::sender_to<detail::acknowledgement_t<I, R>,
                                typename endpoint::ack::endpoint> &&
              ...)
  auto subscribe(R r) && {
    if (!make_)
      throw std::bad_function_call();

    auto make = std::move(make_);

    return detail::erased_child<R, endpoint>(std::move(r), make);
  }
};
namespace detail {
template <class... I, class... Causes, class E, class Actual>
  requires erased_environment<E, Actual>
struct sequence_errors<
    any_sequence_of<
        item_types<I...>,
        completion_signatures<set_value_t(), set_stopped_t(),
                              set_error_t(consumption_error<Causes>)...>,
        E>,
    Actual> {
  using type = types<Causes...>;
};
} // namespace detail
} // namespace flow::execution
