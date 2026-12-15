#pragma once

#include <sched-flow/detail/execution/scheduler.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace sched_flow::v2::execution {

template <class... Domains> struct indeterminate_domain {
  indeterminate_domain() = default;
  constexpr indeterminate_domain(auto &&) noexcept {}

  template <class Tag, sender S, detail::queryable E>
  static constexpr decltype(auto)
  transform_sender(Tag, S &&source, const E &environment) noexcept(
      noexcept(default_domain::transform_sender(Tag(), std::forward<S>(source),
                                                environment))) {
    static_assert((compatible<Domains, Tag, S, E>() && ...));

    return default_domain::transform_sender(Tag(), std::forward<S>(source),
                                            environment);
  }

private:
  template <class Domain, class Tag, class S, class E>
  static consteval bool compatible() {
    if constexpr (requires(S &&source, const E &environment) {
                    Domain().transform_sender(Tag(), std::forward<S>(source),
                                              environment);
                  }) {
      return std::same_as<
          std::decay_t<decltype(Domain().transform_sender(
              Tag(), std::declval<S>(), std::declval<const E &>()))>,
          std::decay_t<decltype(default_domain::transform_sender(
              Tag(), std::declval<S>(), std::declval<const E &>()))>>;
    } else {
      return true;
    }
  }
};

namespace detail {

template <class S, class E> consteval auto completion_domain_type() {
  if constexpr (requires(const E &environment) {
                  get_completion_domain<>(get_env(std::declval<S>()),
                                          environment);
                }) {
    return std::type_identity<std::decay_t<decltype(get_completion_domain<>(
        get_env(std::declval<S>()), std::declval<const E &>()))>>{};
  } else {
    return std::type_identity<default_domain>{};
  }
}

template <class S, class E>
using completion_domain_t =
    typename decltype(completion_domain_type<S, E>())::type;

template <class Tag, class Domain, class S, class E>
concept has_domain_transform = requires(S &&source, const E &environment) {
  Domain().transform_sender(Tag(), std::forward<S>(source), environment);
};

template <class Tag, class Domain, class S, class E>
consteval bool domain_transform_is_nothrow() {
  if constexpr (has_domain_transform<Tag, Domain, S, E>) {
    return noexcept(Domain().transform_sender(Tag(), std::declval<S>(),
                                              std::declval<const E &>()));
  } else {
    return noexcept(default_domain::transform_sender(
        Tag(), std::declval<S>(), std::declval<const E &>()));
  }
}

template <class Tag, class Domain, class S, class E>
constexpr decltype(auto)
transform_once(S &&source, const E &environment) noexcept(
    domain_transform_is_nothrow<Tag, Domain, S, E>()) {
  if constexpr (has_domain_transform<Tag, Domain, S, E>) {
    return Domain().transform_sender(Tag(), std::forward<S>(source),
                                     environment);
  } else {
    return default_domain::transform_sender(Tag(), std::forward<S>(source),
                                            environment);
  }
}

template <class Tag, class Domain, class S, class E> struct transformation {
  using next = decltype(transform_once<Tag, Domain>(std::declval<S>(),
                                                    std::declval<const E &>()));
  static constexpr bool fixed_point =
      std::same_as<std::remove_cvref_t<S>, std::remove_cvref_t<next>>;

  static consteval bool is_nothrow() {
    constexpr bool here = noexcept(transform_once<Tag, Domain>(
        std::declval<S>(), std::declval<const E &>()));
    if constexpr (fixed_point) {
      return here;
    } else {
      return here && next_step<next>::is_nothrow();
    }
  }

  static constexpr decltype(auto)
  call(S &&source, const E &environment) noexcept(is_nothrow()) {
    if constexpr (fixed_point) {
      return transform_once<Tag, Domain>(std::forward<S>(source), environment);
    } else {
      return next_step<next>::call(
          transform_once<Tag, Domain>(std::forward<S>(source), environment),
          environment);
    }
  }

private:
  template <class Next> static consteval auto next_domain() {
    if constexpr (std::same_as<Tag, start_t>) {
      return std::type_identity<Domain>{};
    } else {
      return std::type_identity<completion_domain_t<Next, E>>{};
    }
  }

  template <class Next>
  using next_step =
      transformation<Tag, typename decltype(next_domain<Next>())::type, Next,
                     E>;
};

template <class S, class E>
using completion_transform =
    transformation<set_value_t, completion_domain_t<S, E>, S, E>;

template <class S, class E>
using start_transform =
    transformation<start_t, decltype(get_domain(std::declval<const E &>())),
                   decltype(completion_transform<S, E>::call(
                       std::declval<S>(), std::declval<const E &>())),
                   E>;

template <class D, class Tag, class S, class... A>
concept has_domain_application = requires(D &domain, S &&source, A &&...args) {
  domain.apply_sender(Tag(), std::forward<S>(source), std::forward<A>(args)...);
};

template <class D, class Tag, class S, class... A>
consteval bool domain_application_is_nothrow() {
  if constexpr (has_domain_application<D, Tag, S, A...>) {
    return noexcept(std::declval<D &>().apply_sender(Tag(), std::declval<S>(),
                                                     std::declval<A>()...));
  } else {
    return noexcept(default_domain::apply_sender(Tag(), std::declval<S>(),
                                                 std::declval<A>()...));
  }
}

} // namespace detail

template <sender S, detail::queryable E>
constexpr decltype(auto)
transform_sender(S &&source, const E &environment) noexcept(
    noexcept(detail::start_transform<S, E>::call(
        detail::completion_transform<S, E>::call(std::forward<S>(source),
                                                 environment),
        environment))) {
  return detail::start_transform<S, E>::call(
      detail::completion_transform<S, E>::call(std::forward<S>(source),
                                               environment),
      environment);
}

template <class D, class Tag, sender S, class... A>
  requires(detail::has_domain_application<D, Tag, S, A...> ||
           detail::has_domain_application<default_domain, Tag, S, A...>)
constexpr decltype(auto)
apply_sender(D domain, Tag, S &&source, A &&...args) noexcept(
    detail::domain_application_is_nothrow<D, Tag, S, A...>()) {
  if constexpr (detail::has_domain_application<D, Tag, S, A...>) {
    return domain.apply_sender(Tag(), std::forward<S>(source),
                               std::forward<A>(args)...);
  } else {
    return default_domain::apply_sender(Tag(), std::forward<S>(source),
                                        std::forward<A>(args)...);
  }
}

} // namespace sched_flow::v2::execution
