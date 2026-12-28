#pragma once

#include <flow/detail/execution/scheduler.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace flow::execution {

template <class... Domains> struct indeterminate_domain {
  indeterminate_domain() = default;
  constexpr indeterminate_domain(auto &&) noexcept {}

  template <class Tag, sender S, detail::queryable E>
  static constexpr auto transform_sender(
      Tag, S &&source,
      const E &environment) noexcept(transform_is_nothrow<Tag, S, E>())
      -> detail::default_transform_result_t<Tag, S, E> {
    return default_domain::transform_sender(Tag(), std::forward<S>(source),
                                            environment);
  }

private:
  template <class Tag, class S, class E>
  static consteval bool transform_is_nothrow() {
    static_assert((compatible<Domains, Tag, S, E>() && ...));

    return noexcept(default_domain::transform_sender(
        Tag(), std::declval<S>(), std::declval<const E &>()));
  }

  template <class Domain, class Tag, class S, class E>
  static consteval bool compatible() {
    if constexpr (requires(S &&source, const E &environment) {
                    Domain().transform_sender(Tag(), std::forward<S>(source),
                                              environment);
                  }) {
      return std::same_as<
          std::decay_t<decltype(Domain().transform_sender(
              Tag(), std::declval<S>(), std::declval<const E &>()))>,
          std::decay_t<detail::default_transform_result_t<Tag, S, E>>>;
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

// The library domains expose their result without forming a call to their
// member function, which could instantiate its exception specification.
template <class Domain>
inline constexpr bool uses_default_transform =
    std::same_as<Domain, default_domain>;

template <class... Domains>
inline constexpr bool uses_default_transform<indeterminate_domain<Domains...>> =
    true;

// In unevaluated operands preserve the preceding expression's exact category.
// declval<T>() would turn a prvalue into an xvalue.
template <class T> T transform_input() noexcept;

template <class Tag, class Domain, class S, class E>
consteval auto select_transform_domain() {
  if constexpr (uses_default_transform<Domain>) {
    return std::type_identity<Domain>{};
  } else if constexpr (requires(const E &environment) {
                         Domain().transform_sender(Tag(), transform_input<S>(),
                                                   environment);
                       }) {
    return std::type_identity<Domain>{};
  } else {
    return std::type_identity<default_domain>{};
  }
}

template <class Tag, class Domain, class S, class E>
using selected_transform_domain_t =
    typename decltype(select_transform_domain<Tag, Domain, S, E>())::type;

template <class Tag, class Domain, class S, class E>
struct domain_transform_result {
  using type = decltype(Domain().transform_sender(Tag(), transform_input<S>(),
                                                  std::declval<const E &>()));
};

// The library member deduces its own forwarding parameter from the call.
template <class Tag, class Domain, class S, class E>
  requires uses_default_transform<Domain>
struct domain_transform_result<Tag, Domain, S, E>
    : default_transform_result<
          Tag,
          std::conditional_t<std::is_rvalue_reference_v<S>,
                             std::remove_reference_t<S>, S>,
          E> {};

template <class Tag, class Domain, class S, class E>
using domain_transform_result_t = typename domain_transform_result<
    Tag, selected_transform_domain_t<Tag, Domain, S, E>, S, E>::type;

template <class S, class Next>
inline constexpr bool transform_fixed_point =
    std::same_as<std::remove_cvref_t<S>, std::remove_cvref_t<Next>>;

template <class Domain, class S> struct transform_state {};

template <class... States> struct transform_history {
  template <class State>
  static constexpr bool contains = (std::same_as<State, States> || ...);

  template <class State> using append = transform_history<States..., State>;
};

enum class transform_failure { unavailable_step, void_result, cycle };

template <transform_failure Reason> struct unavailable_transform {
  static constexpr auto failure = Reason;
};

template <class Tag, class Domain, class S, class E,
          class History = transform_history<>>
struct transformation;

template <class E>
using start_domain_t =
    std::decay_t<decltype(get_domain(std::declval<const E &>()))>;

// Completion and start share a continuation so a temporary from a completion
// step remains alive while the start phase consumes its result.
template <class Tag, class Domain, class S, class E, class History>
consteval auto transformation_continuation() {
  using State = transform_state<Domain, S>;
  if constexpr (History::template contains<State>) {
    return std::type_identity<
        unavailable_transform<transform_failure::cycle>>{};
  } else if constexpr (!requires {
                         typename domain_transform_result_t<Tag, Domain, S, E>;
                       }) {
    return std::type_identity<
        unavailable_transform<transform_failure::unavailable_step>>{};
  } else {
    using Next = domain_transform_result_t<Tag, Domain, S, E>;

    using Visited = typename History::template append<State>;
    if constexpr (std::is_void_v<Next>) {
      return std::type_identity<
          unavailable_transform<transform_failure::void_result>>{};
    } else if constexpr (transform_fixed_point<S, Next>) {
      if constexpr (std::same_as<Tag, start_t>) {
        return std::type_identity<std::type_identity<Next>>{};
      } else {
        return std::type_identity<
            transformation<start_t, start_domain_t<E>, Next, E>>{};
      }
    } else if constexpr (std::same_as<Tag, start_t>) {
      return std::type_identity<
          transformation<Tag, Domain, Next, E, Visited>>{};
    } else {
      return std::type_identity<transformation<
          Tag, completion_domain_t<Next, E>, Next, E, Visited>>{};
    }
  }
}

template <class Tag, class Domain, class S, class E, class History>
using transformation_continuation_t =
    typename decltype(transformation_continuation<Tag, Domain, S, E,
                                                  History>())::type;

template <class Tag, class Domain, class S, class E, class History>
struct transformation {
  static constexpr bool valid = false;
  static constexpr auto failure =
      transformation_continuation_t<Tag, Domain, S, E, History>::failure;
};

template <class Tag, class Domain, class S, class E, class History>
  requires requires {
    typename transformation_continuation_t<Tag, Domain, S, E, History>::type;
  }
struct transformation<Tag, Domain, S, E, History> {
  using next = domain_transform_result_t<Tag, Domain, S, E>;
  using continuation =
      transformation_continuation_t<Tag, Domain, S, E, History>;
  using type = typename continuation::type;
  static constexpr bool valid = true;

private:
  using selected_domain = selected_transform_domain_t<Tag, Domain, S, E>;
  static constexpr bool terminal =
      std::same_as<Tag, start_t> && transform_fixed_point<S, next>;

  static constexpr bool step_nothrow =
      noexcept(selected_domain().transform_sender(Tag(), transform_input<S>(),
                                                  std::declval<const E &>()));

  template <class D, class Arg> static consteval bool preserves_step() {
    return requires(const E &env) {
      transform_input<D>().transform_sender(Tag(), transform_input<Arg>(), env);
      requires(!step_nothrow || noexcept(transform_input<D>().transform_sender(
                                    Tag(), transform_input<Arg>(), env)));
    };
  }

public:
  // Keep the forwarding frame for reference consumers. They can return a
  // borrow that must remain valid in every following step, including start.
  // Pass the producer directly to a known by-value consumer. For overload
  // sets, elision is also observable in viability and exception specifications.
  static consteval bool direct_input() {
    if constexpr (std::is_reference_v<S> ||
                  uses_default_transform<selected_domain>) {
      return false;
    } else if constexpr (!preserves_step<selected_domain, S &&>()) {
      return true;
    } else if constexpr (requires { &selected_domain::transform_sender; }) {
      using fn = decltype(&selected_domain::transform_sender);

      using value = std::remove_cv_t<S>;

      return std::is_convertible_v<fn, next (selected_domain::*)(
                                           Tag, value, const E &) const> ||
             std::is_convertible_v<fn, next (selected_domain::*)(Tag, value,
                                                                 const E &)> ||
             std::is_convertible_v<fn, next (*)(Tag, value, const E &)>;
    }

    return false;
  }

  static consteval bool is_nothrow() {
    if constexpr (terminal) {
      return step_nothrow;
    } else {
      return step_nothrow && continuation::is_nothrow();
    }
  }

  template <class Produce>
  static constexpr auto
  evaluate(Produce produce,
           const E &environment) noexcept(noexcept(produce()) && is_nothrow())
      -> type {
    if constexpr (terminal) {
      return selected_domain().transform_sender(Tag(), produce(), environment);
    } else if constexpr (!continuation::direct_input()) {
      return continuation::call(
          selected_domain().transform_sender(Tag(), produce(), environment),
          environment);
    } else if constexpr (!preserves_step<selected_domain &&, S>()) {
      // An explicit object parameter can itself require guaranteed elision.
      return continuation::evaluate(
          [&]() noexcept(step_nothrow && noexcept(produce())) -> next {
            return selected_domain().transform_sender(Tag(), produce(),
                                                      environment);
          },
          environment);
    } else {
      // A produced value can itself borrow from the domain. Keep that
      // domain in the producer until the continuation returns.
      return continuation::evaluate(
          [&, domain = selected_domain()]() mutable noexcept(
              step_nothrow && noexcept(produce())) -> next {
            return std::move(domain).transform_sender(Tag(), produce(),
                                                      environment);
          },
          environment);
    }
  }

  static constexpr auto call(S &&source,
                             const E &environment) noexcept(is_nothrow())
      -> type {
    return evaluate([&]() noexcept -> S && { return std::forward<S>(source); },
                    environment);
  }
};

template <class S, class E>
using sender_transformation =
    transformation<set_value_t, completion_domain_t<S &&, E>, S &&, E>;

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
  requires detail::sender_transformation<S, E>::valid
constexpr auto transform_sender(S &&source, const E &environment) noexcept(
    noexcept(detail::sender_transformation<S, E>::call(std::forward<S>(source),
                                                       environment))) ->
    typename detail::sender_transformation<S, E>::type {
  return detail::sender_transformation<S, E>::call(std::forward<S>(source),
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

} // namespace flow::execution
