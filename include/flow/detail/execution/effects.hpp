#pragma once

#include <flow/detail/execution/protocol.hpp>

#include <concepts>
#include <utility>

namespace flow::execution::detail {

// A site identifies a route, not a scheduler instance. Resolving a route
// still requires a valid query on the child or scheduling resource.
struct unknown_site {};
struct start_site {};
template <class Channel> struct predecessor_site {};
template <class Channel> struct schedule_site {};

template <class E> using forwarded_environment = forwarding_env<E>;

template <class Site, class Signatures> struct terminal_paths;

template <class Site, class... Sigs>
struct terminal_paths<Site, completion_signatures<Sigs...>> {
  using site = Site;
  using signatures = completion_signatures<Sigs...>;

  template <class Channel>
  static constexpr bool contains = count_signatures<Channel, signatures> != 0;

  // Check the actual forwarding categories, including reference results.
  // T and T&& have the same route through a forwarding completion CPO.
  template <class Channel, class... A>
  static constexpr bool accepts =
      (std::same_as<Channel(A &&...),
                    typename signature_parts<Sigs>::forwarded_signature> ||
       ...);
};

template <class... Paths> struct effect_table {
  using signatures = merge_signatures<typename Paths::signatures...>;

  template <class Channel, class Site>
  static constexpr bool uniform = !std::same_as<Site, unknown_site> &&
                                  (Paths::template contains<Channel> || ...) &&
                                  ((!Paths::template contains<Channel> ||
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
