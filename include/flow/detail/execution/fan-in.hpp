#pragma once

#include <flow/detail/execution/transitions.hpp>

#include <atomic>
#include <concepts>
#include <cstddef>
#include <exception>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution {

namespace detail {

template <class E> struct fan_environment {
  inplace_stop_token token;
  [[no_unique_address]] forwarded_environment<E> parent;

  constexpr inplace_stop_token query(get_stop_token_t) const noexcept {
    return token;
  }

  template <forwarding_query_type Q, class... A>
    requires(!std::same_as<Q, get_stop_token_t>) &&
            has_query<forwarded_environment<E>, Q, A...>
  constexpr decltype(auto) query(const Q &tag, A &&...args) const
      noexcept(noexcept(parent.query(tag, std::forward<A>(args)...))) {
    return parent.query(tag, std::forward<A>(args)...);
  }
};

template <class List> struct first_tuple;
template <> struct first_tuple<types<>> {
  using type = std::tuple<>;
};
template <class First, class... Rest>
struct first_tuple<types<First, Rest...>> {
  using type = First;
};

template <class Sig> struct fan_signature {
  static constexpr bool capture_nothrow = captured_completion<Sig>::nothrow;
};
template <class Error> struct fan_signature<set_error_t(Error)> {
  static constexpr bool capture_nothrow =
      std::is_nothrow_constructible_v<std::decay_t<Error>, Error>;
};

template <class Sigs> struct fan_child;
template <class... Sigs> struct fan_child<completion_signatures<Sigs...>> {
  using set = completion_signatures<Sigs...>;
  using value_tuple =
      typename first_tuple<gather_t<set_value_t, decayed_tuple, set>>::type;
  static constexpr bool has_value = count_signatures<set_value_t, set> != 0;
  static constexpr bool has_stop = count_signatures<set_stopped_t, set> != 0;
  static constexpr bool capture_nothrow =
      (fan_signature<Sigs>::capture_nothrow && ...);
  static constexpr bool valid =
      count_signatures<set_value_t, set> <= 1 &&
      (decay_capture_signature<Sigs>::possible && ...);
};

template <class... Sigs> struct fan_traits {
  static constexpr bool can_succeed = (fan_child<Sigs>::has_value && ...);
  static constexpr bool can_stop = (fan_child<Sigs>::has_stop || ...);
  static constexpr bool capture_nothrow =
      (fan_child<Sigs>::capture_nothrow && ...);
  using values = std::conditional_t<
      can_succeed,
      std::tuple<std::optional<typename fan_child<Sigs>::value_tuple>...>,
      std::tuple<>>;
  using error_types =
      typename concatenate<gather_t<set_error_t, std::decay_t, Sigs>...>::type;
  using captured_error_types = std::conditional_t<
      capture_nothrow, error_types,
      typename append<error_types, types<std::exception_ptr>>::type>;

  template <class... A> using value_completion = set_value_t(A...);
  template <class Error> using error_completion = set_error_t(Error);

  template <class... Es>
  using error_completions = unique_signatures<error_completion<Es>...>;

  using flat_values = typename concatenate<
      rebind_t<types, typename fan_child<Sigs>::value_tuple>...>::type;
  using signatures = merge_signatures<
      std::conditional_t<
          can_succeed,
          completion_signatures<rebind_t<value_completion, flat_values>>,
          completion_signatures<>>,
      rebind_t<error_completions, captured_error_types>,
      std::conditional_t<can_stop, completion_signatures<set_stopped_t()>,
                         completion_signatures<>>>;
};

#if defined(FLOW_EXECUTION_CXX26_PACKS)
template <class S, class... E> consteval auto discover_fan_child() {
  auto child = discover_signatures<S, fan_environment<E>...>();
  if constexpr (!valid_signatures<decltype(child)>)
    return child;
  else if constexpr (fan_child<decltype(child)>::valid)
    return child;
  else
    return unavailable_signatures{};
}
#else
template <class... Sigs> consteval auto fan_signatures(Sigs...) {
  if constexpr ((fan_child<Sigs>::valid && ...)) {
    return typename fan_traits<Sigs...>::signatures{};
  } else {
    return unavailable_signatures{};
  }
}
#endif

template <class T> struct fan_error {
  T value;

  template <class E>
  explicit fan_error(E &&error) noexcept(std::is_nothrow_constructible_v<T, E>)
      : value(std::forward<E>(error)) {}
};

enum class fan_disposition { started, error, stopped };

template <class R, class... Sigs> class fan_state {
  using E = env_of_t<R>;
  using Token = stop_token_of_t<E>;
  using Traits = fan_traits<Sigs...>;

  template <class... Es>
  using error_storage = variant_or_empty<std::monostate, fan_error<Es>...>;

  struct stop_callback {
    fan_state *state;
    void operator()() const noexcept { state->request_stop(); }
  };

  using Callback = stop_callback_for_t<Token, stop_callback>;
  static_assert(
      std::is_nothrow_constructible_v<
          Callback, decltype(get_stop_token(std::declval<E>())), stop_callback>,
      "when_all requires nonthrowing stop callback registration");

public:
  template <class Receiver>
  explicit constexpr fan_state(Receiver &&receiver) noexcept(
      std::is_nothrow_constructible_v<R, Receiver>)
      : receiver_(std::forward<Receiver>(receiver)) {}

  fan_state(fan_state &&) = delete;

  auto child_env() noexcept -> fan_environment<E> {
    return {stop_.get_token(),
            forwarded_environment<E>{get_env(std::as_const(receiver_))}};
  }

  void register_stop() noexcept {
    callback_.emplace(get_stop_token(get_env(std::as_const(receiver_))),
                      stop_callback{this});
  }

  template <std::size_t I, class... A> void value(A &&...args) noexcept {
    if constexpr (Traits::can_succeed) {
      if (disposition_.load(std::memory_order_relaxed) ==
          fan_disposition::started) {
        auto &slot = std::get<I>(values_);
        if constexpr (std::is_nothrow_constructible_v<
                          typename std::remove_reference_t<
                              decltype(slot)>::value_type,
                          A...>) {
          slot.emplace(std::forward<A>(args)...);
        } else {
          try {
            slot.emplace(std::forward<A>(args)...);
          } catch (...) {
            error(std::current_exception());
            return;
          }
        }
      }
    }

    arrive();
  }

  template <class Error> void error(Error &&error) noexcept {
    if (disposition_.exchange(fan_disposition::error,
                              std::memory_order_relaxed) !=
        fan_disposition::error) {
      stop_.request_stop();

      using Saved = fan_error<std::decay_t<Error>>;
      if constexpr (std::is_nothrow_constructible_v<Saved, Error>) {
        errors_.template emplace<Saved>(std::forward<Error>(error));
      } else {
        try {
          errors_.template emplace<Saved>(std::forward<Error>(error));
        } catch (...) {
          errors_.template emplace<fan_error<std::exception_ptr>>(
              std::current_exception());
        }
      }
    }

    arrive();
  }

  void stopped() noexcept {
    auto before = fan_disposition::started;
    if (disposition_.compare_exchange_strong(before, fan_disposition::stopped,
                                             std::memory_order_relaxed)) {
      stop_.request_stop();
    }

    arrive();
  }

  void arrive() noexcept {
    if (pending_.fetch_sub(arrival, std::memory_order_acq_rel) == arrival) {
      finish();
    }
  }

private:
  // Each child and the startup frame own an arrival. The external callback
  // owns the low bit while it is using the embedded stop source.
  static constexpr std::size_t external_request = 1;
  static constexpr std::size_t arrival = 2;

  void request_stop() noexcept {
    auto before = pending_.load(std::memory_order_acquire);
    while (before != 0 &&
           !pending_.compare_exchange_weak(before, before | external_request,
                                           std::memory_order_acq_rel,
                                           std::memory_order_acquire)) {
    }
    if (before == 0) {
      return;
    }

    stop_.request_stop();
    if (pending_.fetch_sub(external_request, std::memory_order_acq_rel) ==
        external_request) {
      finish();
    }
  }

  void finish() noexcept {
    callback_.reset();
    switch (disposition_.load(std::memory_order_relaxed)) {
    case fan_disposition::started:
      if constexpr (Traits::can_succeed) {
        std::apply(
            [target = &receiver_](auto &...slots) noexcept {
              auto references = std::tuple_cat(std::apply(
                  [](auto &...args) noexcept {
                    return std::forward_as_tuple(std::move(args)...);
                  },
                  *slots)...);
              std::apply(
                  [target](auto &&...args) noexcept {
                    set_value(std::move(*target),
                              std::forward<decltype(args)>(args)...);
                  },
                  std::move(references));
            },
            values_);
      } else {
        std::terminate();
      }

      return;
    case fan_disposition::error:
      std::visit(
          [target = &receiver_](auto &packet) noexcept {
            if constexpr (std::same_as<std::remove_cvref_t<decltype(packet)>,
                                       std::monostate>) {
              std::terminate();
            } else {
              set_error(std::move(*target), std::move(packet.value));
            }
          },
          errors_);

      return;
    case fan_disposition::stopped:
      if constexpr (Traits::can_stop) {
        set_stopped(std::move(receiver_));
      } else {
        std::terminate();
      }

      return;
    }
  }

  [[no_unique_address]] R receiver_;
  std::atomic<std::size_t> pending_{(sizeof...(Sigs) + 1) * arrival};
  inplace_stop_source stop_;
  std::atomic<fan_disposition> disposition_{fan_disposition::started};
  [[no_unique_address]] typename Traits::values values_;
  rebind_t<error_storage, typename Traits::captured_error_types> errors_;
  std::optional<Callback> callback_;
};

template <class State, class E, std::size_t I> struct fan_receiver {
  using receiver_concept = receiver_tag;

  State *state;

  auto get_env() const noexcept -> fan_environment<E> {
    return state->child_env();
  }

  template <class... A> void set_value(A &&...args) && noexcept {
    state->template value<I>(std::forward<A>(args)...);
  }

  template <class Error> void set_error(Error &&error) && noexcept {
    state->error(std::forward<Error>(error));
  }

  void set_stopped() && noexcept { state->stopped(); }
};

template <class Self, class R, class Indices> class fan_operation;

template <class Op, std::size_t Index> struct fan_child_slot {
  Op operation;
};

template <class Indices, class... Op> struct fan_children;
template <std::size_t... I, class... Op>
struct fan_children<std::index_sequence<I...>, Op...>
    : fan_child_slot<Op, I>... {
  void start() noexcept {
    (execution::start(fan_child_slot<Op, I>::operation), ...);
  }
};

template <class Self, class R, std::size_t... I>
class fan_operation<Self, R, std::index_sequence<I...>> {
  using E = env_of_t<R>;
  template <std::size_t Index> using Child = expression_child_t<Self, Index>;
  using State =
      fan_state<R, completion_signatures_of_t<Child<I>, fan_environment<E>>...>;
  template <std::size_t Index> using Receiver = fan_receiver<State, E, Index>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Destination>
  explicit constexpr fan_operation(
      Self &&self,
      Destination &&
          destination) noexcept(std::is_nothrow_constructible_v<R,
                                                                Destination> &&
                                (noexcept(execution::connect(
                                     std::forward<Self>(self)
                                         .template get<I + 1>(),
                                     Receiver<I>{nullptr})) &&
                                 ...))
      : state_(std::forward<Destination>(destination)),
        children_{
            {execution::connect(std::forward<Self>(self).template get<I + 1>(),
                                Receiver<I>{&state_})}...} {}

  fan_operation(fan_operation &&) = delete;

  void start() & noexcept {
    state_.register_stop();
    children_.start();
    state_.arrive();
  }

private:
  State state_;
  fan_children<std::index_sequence<I...>,
               connect_result_t<Child<I>, Receiver<I>>...>
      children_;
};

// The startup frame, each child, and an external stop callback can all
// own the final arrival. One asynchronous child is already sufficient to
// lose a unique site. A fully inline tree is local with unstoppable input.
template <class Self, class Fan>
struct fan_placement : no_completion_placement {
  template <class S, class E> static consteval bool local() {
    if constexpr (!sender<S>) {
      return true;
    } else if constexpr (transforms_to<S, E, Fan>) {
      using Actual = typename transformed_sender<S, E>::type;

      return []<std::size_t... I>(std::index_sequence<I...>) {
        return (completes_inline<expression_child_t<Actual, I>,
                                 fan_environment<E>>() &&
                ...);
      }(std::make_index_sequence<Fan::child_count>{});
    } else {
      return false;
    }
  }

  template <class Sig, class Attr, class E> static consteval bool conflict() {
    if constexpr (!unstoppable_token<stop_token_of_t<E>>)
      return true;
    else
      return !(local<Self &&, E>() && local<Self &, E>() &&
               local<const Self &&, E>() && local<const Self &, E>());
  }
};

// A unary join used to expose the forwarded child's domain. Preserve
// that transformation hook without promising the child's delivery site.
template <class Attr, class Policy>
struct unary_fan_attrs : completion_attrs<Attr, Policy> {
  using completion_attrs<Attr, Policy>::query;

  template <class Tag, class... E>
  constexpr auto query(get_completion_domain_t<Tag> key,
                       E &&...env) const noexcept
      -> decltype(key(std::declval<const forwarding_env<Attr> &>(),
                      std::forward<E>(env)...)) {
    return key(static_cast<const forwarding_env<Attr> &>(*this),
               std::forward<E>(env)...);
  }
};

template <class Attr, class Policy, class Q>
inline constexpr bool
    permits_query_without_arguments<unary_fan_attrs<Attr, Policy>, Q> =
        permits_query_without_arguments<forwarding_env<Attr>, Q>;

template <class Fan, class Self>
constexpr auto fan_attrs(const Self &self) noexcept {
  using Policy = fan_placement<Self, Fan>;
  if constexpr (Self::child_count == 1) {
    using Attr = decltype(get_env(self.template get<1>()));
    return unary_fan_attrs<Attr, Policy>{child_completion_attrs<Policy>(self)};
  } else
    return completion_attrs<env<>, Policy>{{env<>{}}};
}

} // namespace detail

struct when_all_t {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    return detail::fan_attrs<Self>(self);
  }

  template <sender... S>
    requires(sizeof...(S) > 0)
  constexpr auto operator()(S &&...sources) const
      noexcept(noexcept(detail::make_sender<when_all_t>(
          std::monostate{}, std::forward<S>(sources)...))) {
    return detail::make_sender<when_all_t>(std::monostate{},
                                           std::forward<S>(sources)...);
  }

  template <class Self, class... E> static consteval auto signatures() {
    return []<std::size_t... I>(std::index_sequence<I...>) {
#if defined(FLOW_EXECUTION_CXX26_PACKS)
      return detail::map_signature_queries(
          []<class... Sets>(Sets...) {
            return typename detail::fan_traits<Sets...>::signatures{};
          },
          []<class = void>() {
            return detail::discover_fan_child<
                detail::expression_child_t<Self, I>, E...>();
          }...);
#else
      return detail::map_signatures(
          [](auto... children) { return detail::fan_signatures(children...); },
          detail::discover_signatures<detail::expression_child_t<Self, I>,
                                      detail::fan_environment<E>...>()...);
#endif
    }(std::make_index_sequence<std::remove_cvref_t<Self>::child_count>{});
  }

  template <class Self, class R>
  using operation = detail::fan_operation<
      Self, std::remove_cvref_t<R>,
      std::make_index_sequence<std::remove_cvref_t<Self>::child_count>>;

  template <class Self, receiver R>
  static constexpr auto
  connect(Self &&self, R &&receiver) noexcept(noexcept(operation<Self, R>{
      std::forward<Self>(self), std::forward<R>(receiver)})) {
    return operation<Self, R>{std::forward<Self>(self),
                              std::forward<R>(receiver)};
  }
};

inline constexpr when_all_t when_all{};

struct when_all_with_variant_t {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Fan = decltype(lower(std::declval<Self>(),
                               std::make_index_sequence<Self::child_count>{}));

    return detail::fan_attrs<Fan>(self);
  }

  template <sender... S>
    requires(sizeof...(S) > 0)
  constexpr auto operator()(S &&...sources) const
      noexcept(noexcept(detail::make_sender<when_all_with_variant_t>(
          std::monostate{}, std::forward<S>(sources)...))) {
    return detail::make_sender<when_all_with_variant_t>(
        std::monostate{}, std::forward<S>(sources)...);
  }

  template <class S, class E>
    requires std::same_as<tag_of_t<S>, when_all_with_variant_t>
  static constexpr auto
  transform_sender(set_value_t, S &&source, const E &) noexcept(noexcept(
      lower(std::forward<S>(source),
            std::make_index_sequence<std::remove_cvref_t<S>::child_count>{}))) {
    return lower(
        std::forward<S>(source),
        std::make_index_sequence<std::remove_cvref_t<S>::child_count>{});
  }

  template <class Self, class... E> static consteval auto signatures() {
    using Lowered = decltype(lower(
        std::declval<Self>(),
        std::make_index_sequence<std::remove_cvref_t<Self>::child_count>{}));

    return detail::discover_signatures<Lowered, E...>();
  }

private:
  template <class S, std::size_t... I>
  static constexpr auto
  lower(S &&source, std::index_sequence<I...>) noexcept(noexcept(when_all(
      into_variant(std::forward<S>(source).template get<I + 1>())...))) {
    return when_all(
        into_variant(std::forward<S>(source).template get<I + 1>())...);
  }
};

inline constexpr when_all_with_variant_t when_all_with_variant{};

} // namespace flow::execution
