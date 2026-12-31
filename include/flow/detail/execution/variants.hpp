#pragma once

#include <flow/detail/execution/algorithms.hpp>

#include <concepts>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution {

struct select_t;

namespace detail {

template <class... A>
inline constexpr bool decay_capture_possible =
    (std::is_constructible_v<std::decay_t<A>, A> && ...);

template <class Channel, class Sig>
inline constexpr bool is_channel =
    std::same_as<Channel, typename signature_parts<Sig>::tag>;

template <class Sig> struct decay_capture_signature;
template <class Tag, class... A> struct decay_capture_signature<Tag(A...)> {
  static constexpr bool possible = decay_capture_possible<A...>;
};

template <class... A> struct single_value_type;
template <> struct single_value_type<> {
  using type = void;
};
template <class A> struct single_value_type<A> {
  using type = std::decay_t<A>;
};
template <class First, class Second, class... A>
struct single_value_type<First, Second, A...> {
  using type = decayed_tuple<First, Second, A...>;
};
template <class... A>
using single_value = typename single_value_type<A...>::type;

template <class Sigs>
using single_value_of =
    rebind_t<std::type_identity_t, gather_t<set_value_t, single_value, Sigs>>;

template <class Variant, class... A>
constexpr auto make_value_variant(A &&...args) noexcept(
    noexcept(Variant(decayed_tuple<A...>{std::forward<A>(args)...})))
    -> decltype(Variant(decayed_tuple<A...>{std::forward<A>(args)...})) {
  return Variant(decayed_tuple<A...>{std::forward<A>(args)...});
}

template <class Variant, class Sig> struct variant_signature {
  using type = completion_signatures<Sig>;
};

template <class Variant, class... A>
struct variant_signature<Variant, set_value_t(A...)> {
  using type = merge_signatures<
      completion_signatures<set_value_t(Variant)>,
      std::conditional_t<noexcept(
                             make_value_variant<Variant>(std::declval<A>()...)),
                         completion_signatures<>, exception_signature>>;
};

template <class... Sigs>
consteval auto variant_signatures(completion_signatures<Sigs...>) {
  if constexpr ((decay_capture_signature<Sigs>::possible && ...)) {
    using Variant =
        rebind_t<variant_or_empty, gather_t<set_value_t, decayed_tuple,
                                            completion_signatures<Sigs...>>>;

    return merge_signatures<
        typename variant_signature<Variant, Sigs>::type...>{};
  } else {
    return unavailable_signatures{};
  }
}

template <class Variant> struct variant_policy : forwarding_policy {
  template <class R, class Data, class Channel, class... A>
  static constexpr void complete(unary_context<R, Data> &state, Channel signal,
                                 A &&...args) noexcept {
    if constexpr (std::same_as<Channel, set_value_t>) {
      try_set_value(
          state.receiver, [&]() noexcept(noexcept(make_value_variant<Variant>(
                              std::forward<A>(args)...))) {
            return make_value_variant<Variant>(std::forward<A>(args)...);
          });
    } else {
      signal(std::move(state.receiver), std::forward<A>(args)...);
    }
  }
};

template <class V, class Sig> struct optional_signature {
  using type = completion_signatures<Sig>;
  static constexpr bool valid = true;
};

template <class V, class... A> struct optional_signature<V, set_value_t(A...)> {
  using type = merge_signatures<
      completion_signatures<set_value_t(std::optional<V>)>,
      std::conditional_t<std::is_nothrow_constructible_v<V, A...>,
                         completion_signatures<>, exception_signature>>;
  static constexpr bool valid = std::is_constructible_v<V, A...>;
};

template <class V> struct optional_signature<V, set_stopped_t()> {
  using type = completion_signatures<set_value_t(std::optional<V>)>;
  static constexpr bool valid = true;
};

template <class... Sigs>
consteval auto optional_signatures(completion_signatures<Sigs...>) {
  using Set = completion_signatures<Sigs...>;
  if constexpr (requires { requires(!std::is_void_v<single_value_of<Set>>); }) {
    using Value = single_value_of<Set>;
    if constexpr ((optional_signature<Value, Sigs>::valid && ...)) {
      return merge_signatures<
          typename optional_signature<Value, Sigs>::type...>{};
    } else {
      return unavailable_signatures{};
    }
  } else {
    return unavailable_signatures{};
  }
}

template <class V> struct optional_policy : forwarding_policy {
  template <class R, class Data, class Channel, class... A>
  static constexpr void complete(unary_context<R, Data> &state, Channel signal,
                                 A &&...args) noexcept {
    if constexpr (std::same_as<Channel, set_value_t>) {
      try_set_value(state.receiver,
                    [&]() noexcept(std::is_nothrow_constructible_v<V, A...>) {
                      return std::optional<V>(std::in_place,
                                              std::forward<A>(args)...);
                    });
    } else if constexpr (std::same_as<Channel, set_stopped_t>) {
      set_value(std::move(state.receiver), std::optional<V>{});
    } else {
      signal(std::move(state.receiver), std::forward<A>(args)...);
    }
  }
};

template <class Tag> struct unary_adaptor : sender_adaptor_closure<Tag> {
  template <sender S>
  constexpr auto operator()(S &&source) const
      noexcept(noexcept(make_sender<Tag>(std::monostate{},
                                         std::forward<S>(source)))) {
    return make_sender<Tag>(std::monostate{}, std::forward<S>(source));
  }
};

// Do not look through arbitrary user rewrites. The launch specialization
// recognizes only the concrete lowering implemented by Flow.
template <class S, class Attr> struct route_lowering {
  using type = S;
};

// A forwarding wrapper can remain unchanged while its predecessor moves.
// Validate those predecessors in the same projections used by connect.
template <class Child, class E> consteval bool preserves_child_route();

template <class E, class S>
consteval bool forwarded_route(std::type_identity<S>) {
  return true;
}

template <class E, class Tag, class Data, class Child>
consteval bool
forwarded_route(std::type_identity<sender_expression<Tag, Data, Child>>) {
  if constexpr (std::same_as<Tag, write_env_adaptor>)
    return preserves_child_route<Child, written_environment<Data, const E &>>();
  else if constexpr (std::same_as<Tag, select_t> || std::same_as<Tag, then_t> ||
                     std::same_as<Tag, upon_error_t> ||
                     std::same_as<Tag, upon_stopped_t>)
    return preserves_child_route<Child, forwarded_environment<const E &>>();
  else
    return true;
}

template <class Child, class E> consteval bool preserves_child_route() {
  using Lowered =
      typename route_lowering<Child,
                              std::remove_cvref_t<env_of_t<Child>>>::type;
  if constexpr (!uniform_route_transform<Child, E, Lowered>)
    return false;
  else
    return forwarded_route<E>(std::type_identity<Child>{});
}

template <class Child, bool ConvertsStop> struct packing_forwarding {
  template <class Channel, class... E> static consteval bool forwards() {
    if constexpr (std::same_as<Channel, set_error_t>) {
      // Storing a value may introduce an error on the value resource.
      return false;
    } else if constexpr (!ConvertsStop) {
      return child_channel_can_be_present<Channel, Child,
                                          forwarded_environment<E>...>();
    } else if constexpr (std::same_as<Channel, set_value_t> &&
                         uniform_completion_signatures<
                             Child, forwarded_environment<E>...>()) {
      using Sigs =
          completion_signatures_of_t<Child &&, forwarded_environment<E>...>;

      return count_signatures<set_value_t, Sigs> != 0 &&
             count_signatures<set_stopped_t, Sigs> == 0;
    } else {
      return false;
    }
  }
};

template <bool Optional, class Self, class Child> struct packing_inputs {
  template <class E> static consteval bool preserved() {
    using Fwd = forwarded_environment<const E &>;

    return uniform_route_transform<Self, E, Self> &&
           preserves_child_route<Child, Fwd>();
  }

  // Include payload construction failures before coalescing decayed keys.
  template <class Out, class E, class... In>
  static consteval auto inputs(completion_signatures<In...> sigs) {
    using Sigs = completion_signatures<In...>;
    if constexpr (!preserved<E>()) {
      return route_inputs<types<unknown_site>>{};
    } else if constexpr (Optional) {
      if constexpr (valid_signatures<decltype(optional_signatures(sigs))>) {
        using V = single_value_of<Sigs>;

        return matching_routes<
            Out, terminal_paths<typename decay_completion<In>::type,
                                typename optional_signature<V, In>::type>...>{};
      } else {
        return route_inputs<types<unknown_site>>{};
      }
    } else if constexpr (valid_signatures<decltype(variant_signatures(sigs))>) {
      using V = rebind_t<variant_or_empty,
                         gather_t<set_value_t, decayed_tuple, Sigs>>;

      return matching_routes<
          Out, terminal_paths<typename decay_completion<In>::type,
                              typename variant_signature<V, In>::type>...>{};
    } else {
      return route_inputs<types<unknown_site>>{};
    }
  }
};

template <class Child, class Self, class Map, class Forwarding>
struct projected_placement : inverse_placement<Child, Map> {
  using Inverse = inverse_placement<Child, Map>;

  using dispatch = Forwarding;

  template <class Tag, class... E> static consteval bool forwards() {
    return dispatch::template forwards<Tag, E...>();
  }

  template <class Tag, class E> static consteval auto outputs() {
    if constexpr (uniform_completion_signatures<Self, E>())
      return channel_keys<Tag, completion_signatures_of_t<Self, E>>{};
    else
      return types<>{};
  }

  template <class Tag, class E> static consteval bool preserves_route() {
    using Env = std::remove_cvref_t<E>;

    return Map::template preserved<Env>() &&
           !std::same_as<decltype(outputs<Tag, Env>()), types<>>;
  }

  template <class Attr, class E, class First, class... Rest>
    requires requires(const Attr &attrs, const E &e) {
      Inverse::template shared<First, Rest...>(attrs, e);
    }
  static constexpr auto resolve(const Attr &attrs, const E &e,
                                types<First, Rest...>) noexcept {
    return Inverse::template shared<First, Rest...>(attrs, e);
  }

  // Preserve ordinary forwarding whenever it suffices. Otherwise combine
  // every inverse image, including a stop converted to an empty optional.
  template <class Tag, class Attr, class E>
    requires(!forwards<Tag, const E &>() ||
             !queries_completion<Attr, Tag,
                                 forwarded_environment<const E &>>) &&
            requires(const Attr &attrs, const E &e) {
              resolve(attrs, e, outputs<Tag, E>());
            }
  static constexpr auto channel(const Attr &attrs, const E &e) noexcept {
    return resolve(attrs, e, outputs<Tag, E>());
  }
};

template <class Child, bool ConvertsStop, class Self>
using variant_placement =
    projected_placement<Child, Self, packing_inputs<ConvertsStop, Self, Child>,
                        packing_forwarding<Child, ConvertsStop>>;

} // namespace detail

struct into_variant_t : detail::unary_adaptor<into_variant_t> {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<detail::expression_child_t<const Self &>>;

    return detail::child_completion_attrs<
        detail::variant_placement<Child, false, Self>>(self);
  }

  template <class Self, class... E> static consteval auto signatures() {
    return detail::map_signatures(
        [](auto child) { return detail::variant_signatures(child); },
        detail::discover_signatures<detail::expression_child_t<Self>,
                                    detail::forwarded_environment<E>...>());
  }

  template <class Self, class R>
  using policy = detail::variant_policy<
      value_types_of_t<detail::expression_child_t<Self>,
                       detail::forwarded_environment<env_of_t<R>>>>;

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(noexcept(
      detail::connect_unary<policy<Self, R>>(std::forward<Self>(self),
                                             std::forward<R>(receiver)))) {
    return detail::connect_unary<policy<Self, R>>(std::forward<Self>(self),
                                                  std::forward<R>(receiver));
  }
};

struct stopped_as_optional_t : detail::unary_adaptor<stopped_as_optional_t> {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<detail::expression_child_t<const Self &>>;

    return detail::child_completion_attrs<
        detail::variant_placement<Child, true, Self>>(self);
  }

  template <class Self, class... E> static consteval auto signatures() {
    return detail::map_signatures(
        [](auto child) { return detail::optional_signatures(child); },
        detail::discover_signatures<detail::expression_child_t<Self>,
                                    detail::forwarded_environment<E>...>());
  }

  template <class Self, class R>
  using policy = detail::optional_policy<detail::single_value_of<
      completion_signatures_of_t<detail::expression_child_t<Self>,
                                 detail::forwarded_environment<env_of_t<R>>>>>;

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(noexcept(
      detail::connect_unary<policy<Self, R>>(std::forward<Self>(self),
                                             std::forward<R>(receiver)))) {
    return detail::connect_unary<policy<Self, R>>(std::forward<Self>(self),
                                                  std::forward<R>(receiver));
  }
};

inline constexpr into_variant_t into_variant{};
inline constexpr stopped_as_optional_t stopped_as_optional{};

} // namespace flow::execution
