#pragma once

#include <flow/detail/execution/scheduler.hpp>

#include <concepts>
#include <cstddef>
#include <memory>
#include <tuple>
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
  static constexpr std::size_t count = 0;
  static constexpr bool is_nothrow() { return true; }
};

template <class Step> struct transform_expression;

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

  using input = S;
  using tag = Tag;
  using domain = selected_transform_domain_t<Tag, Domain, S, E>;
  static constexpr std::size_t count = 1 + continuation::count;

  static constexpr bool step_nothrow = noexcept(domain().transform_sender(
      Tag(), transform_input<S>(), std::declval<const E &>()));

  static consteval bool is_nothrow() {
    return step_nothrow && continuation::is_nothrow();
  }

  template <class D, class Arg> static consteval bool preserves_call() {
    return requires(const E &env) {
      {
        transform_input<D>().transform_sender(Tag(), transform_input<Arg>(),
                                              env)
      } -> std::same_as<next>;
      requires(!step_nothrow || noexcept(transform_input<D>().transform_sender(
                                    Tag(), transform_input<Arg>(), env)));
    };
  }

  static constexpr auto call(S &&source,
                             const E &environment) noexcept(is_nothrow())
      -> type {
    return transform_expression<transformation>::call(std::forward<S>(source),
                                                      environment);
  }
};

// Keep the call plan independent of the lifetimes of runtime objects. Append
// each discovered step after its continuation so index zero is the outermost
// call. The plan holds types only, including for nonmovable domains.
template <class Domain, class Tag> struct transform_call {
  using domain = Domain;
  using tag = Tag;
};

template <class... Calls> struct transform_plan {
  template <class D, class T>
  using append = transform_plan<Calls..., transform_call<D, T>>;

  // Any unused slots are on the input side, before the first actual call.
  // Only the original forwarding reference passes through them.
  struct identity {
    template <class S, class E>
    static constexpr S &&transform_sender(int, S &&s, const E &) noexcept {
      return std::forward<S>(s);
    }
  };

  template <std::size_t I>
  using entry =
      std::tuple_element_t<(I < sizeof...(Calls) ? I : sizeof...(Calls)),
                           std::tuple<Calls..., transform_call<identity, int>>>;
  template <std::size_t I> using domain = typename entry<I>::domain;
  template <std::size_t I> using tag = typename entry<I>::tag;

  // One level for forwarding the input, plus the call parentheses. This
  // fits the default Clang parser depth without flags in consumer builds.
  static constexpr std::size_t capacity = 256 - 1;
  template <class S, class E>
  static constexpr decltype(auto) evaluate(S &&s, const E &env) {
    constexpr auto count = sizeof...(Calls);

    static_assert(count <= capacity);

    // Every domain is constructed in the postfix expression of its own
    // call. Even a function returning an elided prvalue between two calls
    // would end the lifetimes of its inner default argument temporaries.
#define FLOW_DETAIL_CALL(I, X) domain<I>().transform_sender(tag<I>(), X, env)
#define FLOW_DETAIL_PAIR(I, X) FLOW_DETAIL_CALL(I, FLOW_DETAIL_CALL(I + 1, X))
#define FLOW_DETAIL_FOUR(I, X) FLOW_DETAIL_PAIR(I, FLOW_DETAIL_PAIR(I + 2, X))
#define FLOW_DETAIL_EIGHT(I, X) FLOW_DETAIL_FOUR(I, FLOW_DETAIL_FOUR(I + 4, X))
#define FLOW_DETAIL_16(I, X) FLOW_DETAIL_EIGHT(I, FLOW_DETAIL_EIGHT(I + 8, X))
#define FLOW_DETAIL_32(I, X) FLOW_DETAIL_16(I, FLOW_DETAIL_16(I + 16, X))
#define FLOW_DETAIL_64(I, X) FLOW_DETAIL_32(I, FLOW_DETAIL_32(I + 32, X))
#define FLOW_DETAIL_128(I, X) FLOW_DETAIL_64(I, FLOW_DETAIL_64(I + 64, X))
#define FLOW_DETAIL_LAST_15(X)                                                 \
  FLOW_DETAIL_EIGHT(                                                           \
      240,                                                                     \
      FLOW_DETAIL_FOUR(248, FLOW_DETAIL_PAIR(252, FLOW_DETAIL_CALL(254, X))))
#define FLOW_DETAIL_LAST_63(X)                                                 \
  FLOW_DETAIL_32(192, FLOW_DETAIL_16(224, FLOW_DETAIL_LAST_15(X)))
#define FLOW_DETAIL_255(X)                                                     \
  FLOW_DETAIL_128(0, FLOW_DETAIL_64(128, FLOW_DETAIL_LAST_63(X)))
    if constexpr (count == 2)
      return FLOW_DETAIL_PAIR(0, std::forward<S>(s));
    else if constexpr (count <= 4)
      return FLOW_DETAIL_FOUR(0, std::forward<S>(s));
    else if constexpr (count <= 8)
      return FLOW_DETAIL_EIGHT(0, std::forward<S>(s));
    else if constexpr (count <= 16)
      return FLOW_DETAIL_16(0, std::forward<S>(s));
    else if constexpr (count <= 32)
      return FLOW_DETAIL_32(0, std::forward<S>(s));
    else if constexpr (count <= 64)
      return FLOW_DETAIL_64(0, std::forward<S>(s));
    else if constexpr (count <= 128)
      return FLOW_DETAIL_128(0, std::forward<S>(s));
    else
      return FLOW_DETAIL_255(std::forward<S>(s));
#undef FLOW_DETAIL_255
#undef FLOW_DETAIL_LAST_63
#undef FLOW_DETAIL_LAST_15
#undef FLOW_DETAIL_128
#undef FLOW_DETAIL_64
#undef FLOW_DETAIL_32
#undef FLOW_DETAIL_16
#undef FLOW_DETAIL_EIGHT
#undef FLOW_DETAIL_FOUR
#undef FLOW_DETAIL_PAIR
#undef FLOW_DETAIL_CALL
  }
};

template <class Step> struct collect_transforms {
  using tail = typename collect_transforms<typename Step::continuation>::type;
  using type =
      typename tail::template append<typename Step::domain, typename Step::tag>;
};
template <class T> struct collect_transforms<transform_terminal<T>> {
  using type = transform_plan<>;
};

// Keep the segmented evaluator for expressions that exceed the portable
// nesting budget. A split can still affect elision or argument lifetime.
// Split only when a chain needs another expression. Prefer a reference
// edge: a forwarding frame then preserves both category and lifetime.
// A prvalue edge is usable only if forwarding preserves viability and
// the exception specification. Never infer the overload from its address.
template <class Step, std::size_t Remaining>
consteval std::size_t transform_boundary() {
  using outer = typename Step::continuation;

  using value = typename Step::next;
  if constexpr (std::is_reference_v<value>) {
    return 1;
  } else {
    if constexpr (Remaining > 1) {
      constexpr auto later = transform_boundary<outer, Remaining - 1>();
      if constexpr (later != 0)
        return 1 + later;
    }
    if constexpr (outer::template preserves_call<typename outer::domain,
                                                 value &&>())
      return 1;

    return 0;
  }
}

template <class Step, std::size_t Direct> struct transform_stack {
  using step = Step;
  using domain = typename Step::domain;
  using tag = typename Step::tag;
  using input = typename Step::input;

  // Domains outside the first expression must already exist when its
  // innermost call runs. Keep them in reverse evaluation order.
  // Only test an unambiguous member. Converting an overload set to a
  // function pointer would say nothing about the actual selected overload.
  template <class R, class... Args>
  static void by_value_object(R (*)(domain, Args...));

  static constexpr bool first = Direct != 0;
  static constexpr bool direct =
      first ||
      (std::is_trivially_default_constructible_v<domain> &&
       std::is_trivially_destructible_v<domain>) ||
      !Step::template preserves_call<domain &&, input>() || requires {
        &domain::transform_sender;
        by_value_object(&domain::transform_sender);
      };

  transform_stack<typename Step::continuation, Direct == 0 ? 0 : Direct - 1>
      outer;
  static constexpr bool binds = !direct || decltype(outer)::binds;
  using storage = std::conditional_t<direct, std::type_identity<void>, domain>;
  std::conditional_t<direct, std::type_identity<void>, domain *> current{};

  constexpr void bind(storage &&object = storage()) noexcept {
    if constexpr (!direct)
      current = std::addressof(object);
  }

  constexpr decltype(auto) get() noexcept(Step::step_nothrow) {
    if constexpr (direct)
      return domain();
    else
      return std::move(*current);
  }

  static constexpr tag phase() noexcept { return tag(); }
};

template <class Result, std::size_t Direct>
struct transform_stack<transform_terminal<Result>, Direct> {
  static constexpr bool binds = false;
};

template <std::size_t I, class Stack>
constexpr auto &transform_at(Stack &stack) noexcept {
  if constexpr (I == 0)
    return stack;
  else
    return transform_at<I - 1>(stack.outer);
}

template <class Step> struct transform_expression {
  using result = typename Step::type;
  static constexpr std::size_t size = [] {
    if constexpr (Step::count <= 32) {
      return Step::count;
    } else {
      constexpr auto boundary = transform_boundary<Step, 32>();
      return boundary == 0 ? std::size_t{32} : boundary;
    }
  }();

  template <class S, class E>
  static constexpr auto call(S &&source,
                             const E &env) noexcept(Step::is_nothrow())
      -> result {
    if constexpr (Step::count <= transform_plan<>::capacity) {
      using plan = typename collect_transforms<Step>::type;
      return plan::evaluate(std::forward<S>(source), env);
    } else {
      return segmented(std::forward<S>(source), env);
    }
  }

  template <class S, class E>
  static constexpr auto segmented(S &&source, const E &env) -> result {
    transform_stack<Step, size> stack;

    // Construct the outer domains in reverse step order. Keep both the
    // domains and any temporaries bound to constructor default arguments
    // alive until evaluation finishes, including during unwinding.
    constexpr auto bindings = decltype(stack)::binds ? Step::count - size : 0;

    return [&]<std::size_t... I>(std::index_sequence<I...>) -> result {
      return (
          transform_at<Step::count - 1 - I>(stack).bind(), ...,
          evaluate([&]() noexcept -> S && { return std::forward<S>(source); },
                   env, stack));
    }(std::make_index_sequence<bindings>{});
  }

  // Pad on the source side with the producer itself, never a materialized
  // result. Only the innermost real call consumes the producer's prvalue.
  template <bool Last> struct prefix {
    using domain = prefix;
    constexpr prefix get() const noexcept { return {}; }
    static constexpr int phase() noexcept { return 0; }

    template <class Produce, class E>
    constexpr decltype(auto) transform_sender(int, Produce &produce,
                                              const E &) const {
      if constexpr (Last)
        return produce();
      else
        return (produce);
    }
  };

  template <std::size_t I, class Stack>
  static constexpr decltype(auto) slot(Stack &stack) noexcept {
    if constexpr (I >= size)
      return prefix<I == size>{};
    else
      return transform_at<size - 1 - I>(stack);
  }

  template <class Produce, class E, class Stack>
  static constexpr auto evaluate(Produce produce, const E &env, Stack &stack)
      -> result {
    // Each expansion is a single nested expression. A function around
    // even one of these calls would retire its own argument temporaries.
#define FLOW_DETAIL_CALL(I, X)                                                 \
  FLOW_DETAIL_DOMAIN(I).transform_sender(slot<I>(stack).phase(), X, env)
#define FLOW_DETAIL_PAIR(I, X) FLOW_DETAIL_CALL(I, FLOW_DETAIL_CALL(I + 1, X))
#define FLOW_DETAIL_FOUR(I, X) FLOW_DETAIL_PAIR(I, FLOW_DETAIL_PAIR(I + 2, X))
#define FLOW_DETAIL_EIGHT(I, X) FLOW_DETAIL_FOUR(I, FLOW_DETAIL_FOUR(I + 4, X))
#define FLOW_DETAIL_SIXTEEN(I, X)                                              \
  FLOW_DETAIL_EIGHT(I, FLOW_DETAIL_EIGHT(I + 8, X))
#define FLOW_DETAIL_BLOCK                                                      \
  FLOW_DETAIL_SIXTEEN(0, FLOW_DETAIL_SIXTEEN(16, FLOW_DETAIL_CALL(32, produce)))

    // A producer is needed only when there is no viable forwarding edge.
    // It preserves direct initialization but ends its own full-expression.
#define FLOW_DETAIL_CONTINUE                                                   \
  auto &rest = transform_at<size>(stack);                                      \
  using outer = typename std::remove_reference_t<decltype(rest)>::step;        \
  using tail = transform_expression<outer>;                                    \
  using value = typename outer::input;                                         \
  if constexpr (outer::template preserves_call<typename outer::domain,         \
                                               value &&>()) {                  \
    return tail::forward(FLOW_DETAIL_BLOCK, env, rest);                        \
  } else {                                                                     \
    return tail::evaluate([&]() -> value { return FLOW_DETAIL_BLOCK; }, env,   \
                          rest);                                               \
  }

    if constexpr (Stack::first) {
      // Construct in the postfix expression itself. A helper returning
      // domain() ends the lifetime of constructor default arguments.
#define FLOW_DETAIL_DOMAIN(I)                                                  \
  typename std::remove_cvref_t<decltype(slot<I>(stack))>::domain()
      FLOW_DETAIL_CONTINUE
#undef FLOW_DETAIL_DOMAIN
    } else {
#define FLOW_DETAIL_DOMAIN(I) slot<I>(stack).get()
      if constexpr (Step::count == size)
        return FLOW_DETAIL_BLOCK;
      else {
        FLOW_DETAIL_CONTINUE
      }
#undef FLOW_DETAIL_DOMAIN
    }
#undef FLOW_DETAIL_CONTINUE
#undef FLOW_DETAIL_BLOCK
#undef FLOW_DETAIL_SIXTEEN
#undef FLOW_DETAIL_EIGHT
#undef FLOW_DETAIL_FOUR
#undef FLOW_DETAIL_PAIR
#undef FLOW_DETAIL_CALL
  }

  template <class E, class Stack>
  static constexpr auto forward(typename Step::input &&source, const E &env,
                                Stack &stack) -> result {
    return evaluate(
        [&]() noexcept -> typename Step::input && {
          return std::forward<typename Step::input>(source);
        },
        env, stack);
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
