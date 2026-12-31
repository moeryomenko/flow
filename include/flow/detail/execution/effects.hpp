#pragma once

#include <flow/detail/execution/protocol.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace flow::execution::detail {

// A site identifies a route, not a scheduler instance. Resolving a route
// still requires a valid query on the child or scheduling resource.
struct unknown_site {};
struct start_site {};
template <class Channel> struct predecessor_site {};
template <class Channel> struct schedule_site {};

template <class E> using forwarded_environment = forwarding_env<E>;

template <class Signature> struct decay_completion;
template <class Tag, class... A> struct decay_completion<Tag(A...)> {
  using type = Tag(std::decay_t<A>...);
};

template <class Site, class Signatures> struct terminal_paths;

template <class Site, class... Sigs>
struct terminal_paths<Site, completion_signatures<Sigs...>> {
  using site = Site;
  using signatures = completion_signatures<Sigs...>;

  template <class Channel>
  static constexpr bool contains = count_signatures<Channel, signatures> != 0;

  template <class Signature>
  static constexpr bool contains_signature =
      (std::same_as<Signature, typename decay_completion<Sigs>::type> || ...);

  // Check the actual forwarding categories, including reference results.
  // T and T&& have the same route through a forwarding completion CPO.
  template <class Channel, class... A>
  static constexpr bool accepts =
      (std::same_as<Channel(A &&...),
                    typename signature_parts<Sigs>::forwarded_signature> ||
       ...);
};

// Only instantiate from a terminal handler, after overload resolution.
// Retain the transformed child, adapter and both signatures in diagnostics.
template <class Sender, class Adapter, class Actual, class Expected>
struct child_completion;

template <class Sender, class Adapter, class Actual, class... Expected>
struct child_completion<Sender, Adapter, Actual,
                        completion_signatures<Expected...>> {
  static constexpr bool valid =
      (std::same_as<Actual,
                    typename signature_parts<Expected>::forwarded_signature> ||
       ...);
  static_assert(valid, "FLOW_UNDECLARED_COMPLETION");
};

template <class Child, class E, class Adapter, class Channel, class... A>
inline constexpr bool declared_completion =
    child_completion<typename transformed_sender<Child, E>::type, Adapter,
                     Channel(A &&...),
                     completion_signatures_of_t<Child, E>>::valid;

// Invert one step of the effect table. Inspect the original argument
// categories for overload selection, then deduplicate the snapshot keys.
template <class List> struct route_inputs {
  static constexpr bool multiple = true;
};
template <> struct route_inputs<types<>> {
  static constexpr bool multiple = false;
};
template <class Sig> struct route_inputs<types<Sig>> {
  using single = Sig;
  static constexpr bool multiple = false;
};

template <class Out, class... Paths>
using matching_routes = route_inputs<typename unique_list<typename concatenate<
    std::conditional_t<Paths::template contains_signature<Out>,
                       types<typename Paths::site>, types<>>...>::type>::type>;

template <class... Paths> struct effect_table {
  using signatures = merge_signatures<typename Paths::signatures...>;

  template <class Out> using sites = matching_routes<Out, Paths...>;

  template <class Channel, class Site>
  static constexpr bool uniform = !std::same_as<Site, unknown_site> &&
                                  (Paths::template contains<Channel> || ...) &&
                                  ((!Paths::template contains<Channel> ||
                                    std::same_as<Site, typename Paths::site>) &&
                                   ...);

  // Same scheduler type is not evidence that two paths share a resource.
  template <class Signature, class Site>
  static constexpr bool uniform_signature =
      !std::same_as<Site, unknown_site> &&
      (Paths::template contains_signature<Signature> || ...) &&
      ((!Paths::template contains_signature<Signature> ||
        std::same_as<Site, typename Paths::site>) &&
       ...);

  template <class Site, class Channel, class R, class... A>
    requires((std::same_as<Site, typename Paths::site> &&
              Paths::template accepts<Channel, A...>) ||
             ...)
  static constexpr void emit(Channel signal, R &&receiver,
                             A &&...args) noexcept {
    signal(std::forward<R>(receiver), std::forward<A>(args)...);
  }
};

} // namespace flow::execution::detail
