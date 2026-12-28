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

template <class Result> struct transform_terminal {
  using type = Result;
  static constexpr bool direct_input = false;
  static constexpr bool ends_expression = true;
  struct domains {};
};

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
        return std::type_identity<transform_terminal<Next>>{};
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

  // The last two calls before a forwarding frame share a full-expression.
  // It lasts through every use of a borrow from either input. Otherwise keep
  // the input alive in its own frame unless elision is required or the
  // consumer is known to take the input by value.
  static consteval bool use_direct_input() {
    if constexpr (std::is_reference_v<S> ||
                  uses_default_transform<selected_domain>) {
      return false;
    } else if constexpr (nested || !preserves_step<selected_domain, S &&>()) {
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

  // Calling a member with a stored domain normally just binds an
  // implicit object reference. An explicit object parameter passed by
  // value may require the original prvalue instead.
  template <class R, class... Args>
  static void by_value_object(R (*)(selected_domain, Args...));

  static constexpr bool nested =
      !continuation::direct_input || continuation::ends_expression;

  // With no construction or destruction effects the nested expression
  // can also keep a domain prvalue for overloaded explicit object calls.
  static constexpr bool direct_domain =
      (nested && std::is_trivially_default_constructible_v<selected_domain> &&
       std::is_trivially_destructible_v<selected_domain>) ||
      !preserves_step<selected_domain &&, S>() || requires {
        &selected_domain::transform_sender;
        by_value_object(&selected_domain::transform_sender);
      };

public:
  struct domains {
    // The outermost postfix expression is sequenced first. Keeping its
    // domain first also delays its destruction until after inner domains.
    typename continuation::domains outer;
    using storage = std::conditional_t<direct_domain, std::type_identity<void>,
                                       selected_domain>;
    storage current = storage();

    constexpr decltype(auto) get() noexcept(step_nothrow) {
      if constexpr (direct_domain) {
        return selected_domain();
      } else {
        return std::move(current);
      }
    }
  };

  using tag = Tag;
  static constexpr bool ends_expression = !continuation::direct_input;
  static constexpr bool direct_input = use_direct_input();

  static consteval bool is_nothrow() {
    if constexpr (terminal) {
      return step_nothrow;
    } else {
      return step_nothrow && continuation::is_nothrow();
    }
  }

  template <class Produce>
  static constexpr auto evaluate(Produce produce, const E &environment,
                                 domains &stack) noexcept(noexcept(produce()) &&
                                                          is_nothrow())
      -> type {
    if constexpr (terminal) {
      return stack.get().transform_sender(Tag(), produce(), environment);
    } else if constexpr (!continuation::direct_input) {
      return continuation::forward(
          stack.get().transform_sender(Tag(), produce(), environment),
          environment, stack.outer);
    } else if constexpr (continuation::ends_expression) {
      // Nest adjacent consumers so the first parameter survives the
      // second call, including during unwinding.
      using tail = typename continuation::continuation;

      using outer_tag = typename continuation::tag;
      if constexpr (std::same_as<tail, transform_terminal<type>>) {
        return stack.outer.get().transform_sender(
            outer_tag(),
            stack.get().transform_sender(Tag(), produce(), environment),
            environment);
      } else {
        return tail::forward(
            stack.outer.get().transform_sender(
                outer_tag(),
                stack.get().transform_sender(Tag(), produce(), environment),
                environment),
            environment, stack.outer.outer);
      }
    } else {
      return continuation::evaluate(
          [&]() noexcept(step_nothrow && noexcept(produce())) -> next {
            return stack.get().transform_sender(Tag(), produce(), environment);
          },
          environment, stack.outer);
    }
  }

  static constexpr auto forward(S &&source, const E &environment,
                                domains &stack) noexcept(is_nothrow()) -> type {
    return evaluate([&]() noexcept -> S && { return std::forward<S>(source); },
                    environment, stack);
  }

  static constexpr auto call(S &&source,
                             const E &environment) noexcept(is_nothrow())
      -> type {
    domains stack;
    return transformation::forward(std::forward<S>(source), environment, stack);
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
