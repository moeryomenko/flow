#pragma once

#include <flow/detail/execution/variants.hpp>

#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

namespace flow::execution {
namespace detail {

template <class Indices, class Sig> struct selected_signature {
  using type = completion_signatures<Sig>;
};

template <std::size_t... I, class... A>
struct selected_signature<std::index_sequence<I...>, set_value_t(A...)> {
  using Keys = types<std::integral_constant<std::size_t, I>...>;

  static consteval auto project() {
    if constexpr (((I < sizeof...(A)) && ...) &&
                  std::same_as<Keys, typename unique_list<Keys>::type>) {
      return completion_signatures<set_value_t(
          std::tuple_element_t<I, std::tuple<A...>>...)>{};
    } else {
      return unavailable_signatures{};
    }
  }

  using type = decltype(project());
};

template <class Self>
using select_indices = std::remove_cvref_t<expression_data_t<Self>>;

template <class Self, class... In>
consteval auto select_signatures(completion_signatures<In...>) {
  if constexpr ((valid_signatures<typename selected_signature<
                     select_indices<Self>, In>::type> &&
                 ...)) {
    return merge_signatures<
        typename selected_signature<select_indices<Self>, In>::type...>{};
  } else {
    return unavailable_signatures{};
  }
}

template <class Self, class Child> struct selection_inputs {
  template <class E> static consteval bool preserved() {
    return uniform_route_transform<Self, E, Self> &&
           preserves_child_route<Child, forwarded_environment<const E &>>();
  }

  // Invert the projection before merging equal outputs. A single projected
  // value may need a proof covering several distinct predecessor signatures.
  template <class Out, class E, class... In>
  static consteval auto inputs(completion_signatures<In...> sigs) {
    if constexpr (preserved<E>() &&
                  valid_signatures<decltype(select_signatures<Self>(sigs))>) {
      return matching_routes<
          Out, terminal_paths<typename decay_completion<In>::type,
                              typename selected_signature<select_indices<Self>,
                                                          In>::type>...>{};
    } else {
      return route_inputs<types<unknown_site>>{};
    }
  }

  template <class Tag, class... E> static consteval bool forwards() {
    return child_channel_can_be_present<Tag, Child,
                                        forwarded_environment<E>...>();
  }
};

template <class Child> struct select_policy : forwarding_policy {
  using source = Child;
  template <class R, std::size_t... I, class Channel, class... A>
  static constexpr void
  complete(unary_context<R, std::index_sequence<I...>> &state, Channel signal,
           A &&...args) noexcept {
    if constexpr (std::same_as<Channel, set_value_t>) {
      auto refs = std::forward_as_tuple(std::forward<A>(args)...);
      signal(std::move(state.receiver), std::get<I>(std::move(refs))...);
    } else {
      signal(std::move(state.receiver), std::forward<A>(args)...);
    }
  }
};

} // namespace detail

struct select_t {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<detail::expression_child_t<const Self &>>;

    using Map = detail::selection_inputs<Self, Child>;

    return detail::child_completion_attrs<
        detail::projected_placement<Child, Self, Map, Map>>(self);
  }

  template <class Self, class... E> static consteval auto signatures() {
    return detail::map_signatures(
        [](auto child) { return detail::select_signatures<Self>(child); },
        detail::discover_signatures<detail::expression_child_t<Self>,
                                    detail::forwarded_environment<E>...>());
  }

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(detail::connect_unary<
               detail::select_policy<detail::expression_child_t<Self>>>(
          std::forward<Self>(self), std::forward<R>(receiver)))) {
    return detail::connect_unary<
        detail::select_policy<detail::expression_child_t<Self>>>(
        std::forward<Self>(self), std::forward<R>(receiver));
  }
};

namespace detail {
template <std::size_t... I>
struct select_adaptor : sender_adaptor_closure<select_adaptor<I...>> {
  constexpr auto operator()() const noexcept { return *this; }

  template <sender S>
  constexpr auto operator()(S &&source) const
      noexcept(noexcept(make_sender<select_t>(std::index_sequence<I...>{},
                                              std::forward<S>(source)))) {
    return make_sender<select_t>(std::index_sequence<I...>{},
                                 std::forward<S>(source));
  }
};
} // namespace detail

template <std::size_t... I>
inline constexpr detail::select_adaptor<I...> select{};

} // namespace flow::execution
