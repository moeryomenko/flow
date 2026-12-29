#pragma once

#include <flow/detail/execution/awaitable-types.hpp>
#include <flow/detail/execution/operations.hpp>

#include <concepts>
#include <tuple>
#include <type_traits>
#include <utility>

#if !defined(__has_builtin)
#error "Flow execution requires structured-binding-size support"
#elif !__has_builtin(__builtin_structured_binding_size)
#error "Flow execution requires structured-binding-size support"
#endif

namespace flow::execution {

struct sender_tag {};
struct scheduler_tag {};

template <class S>
inline constexpr bool enable_sender = requires {
  requires std::derived_from<typename S::sender_concept, sender_tag>;
} || detail::is_awaitable<S, detail::env_promise<env<>>>;

template <class S>
concept sender = enable_sender<std::remove_cvref_t<S>> &&
                 requires(const std::remove_cvref_t<S> &source) {
                   { get_env(source) } -> detail::queryable;
                 } && std::move_constructible<std::remove_cvref_t<S>> &&
                 std::constructible_from<std::remove_cvref_t<S>, S>;

namespace detail {

template <class Tag, class Data, class... Children> class sender_expression;

template <class> struct expression_tag {};
template <class Tag, class Data, class... Children>
struct expression_tag<sender_expression<Tag, Data, Children...>> {
  using type = Tag;
};

template <class T, class GetterResult>
constexpr bool tuple_reference_initializable = std::is_convertible_v<
    GetterResult,
    std::conditional_t<std::is_lvalue_reference_v<GetterResult>, T &, T &&>>;

// ADL is safe only when member lookup cannot select a hidden or deleted get.
// Inheriting a fallback makes any existing name ambiguous, even if private.
struct tuple_get_fallback {
  int get;
};
template <class T> struct tuple_get_probe : T, tuple_get_fallback {};

template <class T> consteval bool tuple_adl_is_unambiguous() {
  using Value = std::remove_cv_t<T>;
  if constexpr (!std::is_class_v<Value> || std::is_final_v<Value> ||
                std::is_polymorphic_v<Value> ||
                std::is_base_of_v<tuple_get_fallback, Value>) {
    return false;
  } else {
    return requires { &tuple_get_probe<Value>::get; };
  }
}

template <std::size_t Index, class S> consteval bool tuple_binding_element() {
  using Object = std::remove_reference_t<S>;
  if constexpr (!requires {
                  typename std::tuple_element_t<Index,
                                                std::remove_cv_t<Object>>;
                }) {
    return false;
  } else if constexpr (!requires {
                         typename std::tuple_element_t<Index, Object>;
                       }) {
    return false;
  } else {
    using Element = std::tuple_element_t<Index, Object>;
    if constexpr (std::is_void_v<Element>) {
      return false;
    } else if constexpr (requires {
                           std::declval<S>().template get<Index>();
                         }) {
      return tuple_reference_initializable<
          Element, decltype(std::declval<S>().template get<Index>())>;
    } else if constexpr (tuple_adl_is_unambiguous<Object>() &&
                         requires { get<Index>(std::declval<S>()); }) {
      return tuple_reference_initializable<Element, decltype(get<Index>(
                                                        std::declval<S>()))>;
    } else {
      return false;
    }
  }
}

template <class S, std::size_t... Indices>
consteval bool tuple_sender_binding(std::index_sequence<Indices...>) {
  return sizeof...(Indices) >= 2 &&
         (tuple_binding_element<Indices, S>() && ...);
}

template <class T> consteval bool member_sender_binding() {
  // A binding declared in a function body cannot report substitution failure.
  return requires { requires __builtin_structured_binding_size(T) >= 2; };
}

template <class S> constexpr auto structured_sender_tag(S &&source) {
#if !defined(FLOW_EXECUTION_CXX26_PACKS)
  (void)source;
  using Object = std::remove_reference_t<S>;
  if constexpr (requires { std::tuple_size<Object>::value; }) {
    // The caller has already checked every binding and the minimum arity.
    using First = std::tuple_element_t<0, Object>;
    if constexpr (requires { auto(std::declval<First &>()); })
      return std::type_identity<decltype(auto(std::declval<First &>()))>{};
    else
      return std::type_identity<void>{};
  } else if constexpr (member_sender_binding<Object>()) {
    // C++23 has no structured binding packs; support up to 16 elements.
    if constexpr (__builtin_structured_binding_size(Object) == 2) {
      auto &&[tag, field1] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 3) {
      auto &&[tag, field1, field2] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 4) {
      auto &&[tag, field1, field2, field3] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 5) {
      auto &&[tag, field1, field2, field3, field4] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 6) {
      auto &&[tag, field1, field2, field3, field4, field5] =
          std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 7) {
      auto &&[tag, field1, field2, field3, field4, field5, field6] =
          std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 8) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7] =
          std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 9) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 10) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 11) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9, field10] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 12) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9, field10, field11] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 13) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9, field10, field11, field12] =
          std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 14) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9, field10, field11, field12, field13] =
          std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 15) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9, field10, field11, field12, field13, field14] =
          std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else if constexpr (__builtin_structured_binding_size(Object) == 16) {
      auto &&[tag, field1, field2, field3, field4, field5, field6, field7,
              field8, field9, field10, field11, field12, field13, field14,
              field15] = std::forward<S>(source);
      if constexpr (requires { auto(tag); })
        return std::type_identity<decltype(auto(tag))>{};
      else
        return std::type_identity<void>{};
    } else {
      return std::type_identity<void>{};
    }
  } else {
    return std::type_identity<void>{};
  }
#else
  auto &&[... members] = std::forward<S>(source);
  if constexpr (sizeof...(members) < 2) {
    return std::type_identity<void>{};
  } else if constexpr (requires { auto(members...[0]); }) {
    return std::type_identity<decltype(auto(members...[0]))>{};
  } else {
    return std::type_identity<void>{};
  }
#endif
}

template <class S> consteval auto sender_tag_type() {
  using Value = std::remove_cvref_t<S>;

  using Object = std::remove_reference_t<S>;
  if constexpr (requires { typename expression_tag<Value>::type; }) {
    return std::type_identity<typename expression_tag<Value>::type>{};
  } else if constexpr (requires { std::tuple_size<Object>::value; }) {
    if constexpr (requires {
                    typename std::integral_constant<
                        std::size_t, std::tuple_size<Object>::value>;
                  }) {
      if constexpr (tuple_sender_binding<S>(
                        std::make_index_sequence<std::tuple_size_v<Object>>{}))
        return decltype(structured_sender_tag(std::declval<S>())){};
      else
        return std::type_identity<void>{};
    } else {
      return std::type_identity<void>{};
    }
  } else if constexpr (member_sender_binding<Object>()) {
    return decltype(structured_sender_tag(std::declval<S>())){};
  } else {
    return std::type_identity<void>{};
  }
}

template <class S>
using sender_tag_t = typename decltype(sender_tag_type<S>())::type;

} // namespace detail

template <sender S>
  requires(!std::is_void_v<detail::sender_tag_t<S>>)
using tag_of_t = detail::sender_tag_t<S>;

namespace detail {

template <class Tag, class S, class E>
concept has_tag_transform = requires(S &&source, const E &env) {
  tag_of_t<S>().transform_sender(Tag(), std::forward<S>(source), env);
};

template <class Tag, class S, class E> struct default_transform_result {};

template <class Tag, sender S, queryable E>
  requires has_tag_transform<Tag, S, E>
struct default_transform_result<Tag, S, E> {
  using type = decltype(tag_of_t<S>().transform_sender(
      Tag(), std::declval<S>(), std::declval<const E &>()));
};

template <class Tag, sender S, queryable E>
  requires(!has_tag_transform<Tag, S, E>) &&
          requires { static_cast<S>(std::declval<S>()); }
struct default_transform_result<Tag, S, E> {
  using type = S;
};

template <class Tag, class S, class E>
using default_transform_result_t =
    typename default_transform_result<Tag, S, E>::type;

} // namespace detail

struct default_domain {
private:
  template <class Tag, class S, class E>
  static consteval bool transform_is_nothrow() {
    if constexpr (detail::has_tag_transform<Tag, S, E>) {
      return noexcept(tag_of_t<S>().transform_sender(
          Tag(), std::declval<S>(), std::declval<const E &>()));
    } else {
      return noexcept(static_cast<S>(std::declval<S>()));
    }
  }

public:
  template <class Tag, sender S, detail::queryable E>
  static constexpr auto
  transform_sender(Tag, S &&source,
                   const E &env) noexcept(transform_is_nothrow<Tag, S, E>())
      -> detail::default_transform_result_t<Tag, S, E> {
    if constexpr (detail::has_tag_transform<Tag, S, E>) {
      return tag_of_t<S>().transform_sender(Tag(), std::forward<S>(source),
                                            env);
    } else {
      return static_cast<S>(std::forward<S>(source));
    }
  }

  template <class Tag, sender S, class... A>
    requires requires(S &&source, A &&...args) {
      Tag().apply_sender(std::forward<S>(source), std::forward<A>(args)...);
    }
  static constexpr decltype(auto)
  apply_sender(Tag, S &&source, A &&...args) noexcept(noexcept(
      Tag().apply_sender(std::forward<S>(source), std::forward<A>(args)...))) {
    return Tag().apply_sender(std::forward<S>(source),
                              std::forward<A>(args)...);
  }
};

struct schedule_t {
  template <class S>
    requires requires(S &&scheduler) {
      { std::forward<S>(scheduler).schedule() } -> sender;
    }
  constexpr decltype(auto) operator()(S &&scheduler) const
      noexcept(noexcept(std::forward<S>(scheduler).schedule())) {
    return std::forward<S>(scheduler).schedule();
  }
};

inline constexpr schedule_t schedule{};

enum class forward_progress_guarantee { concurrent, parallel, weakly_parallel };
struct get_forward_progress_guarantee_t;

template <class S>
concept scheduler =
    std::derived_from<typename std::remove_cvref_t<S>::scheduler_concept,
                      scheduler_tag> &&
    detail::queryable<S> && std::equality_comparable<std::remove_cvref_t<S>> &&
    std::copyable<std::remove_cvref_t<S>> &&
    requires(S &&resource, const get_forward_progress_guarantee_t &query) {
      { schedule(std::forward<S>(resource)) } -> sender;
      {
        std::as_const(resource).query(query)
      } noexcept -> std::same_as<forward_progress_guarantee>;
    };

struct get_forward_progress_guarantee_t {
  template <scheduler S>
  constexpr forward_progress_guarantee operator()(S &&resource) const noexcept;
};

inline constexpr get_forward_progress_guarantee_t
    get_forward_progress_guarantee{};

template <scheduler S>
constexpr forward_progress_guarantee
get_forward_progress_guarantee_t::operator()(S &&resource) const noexcept {
  return std::as_const(resource).query(get_forward_progress_guarantee);
}

template <scheduler S>
using schedule_result_t = decltype(schedule(std::declval<S>()));

template <class Tag> struct get_completion_scheduler_t;
template <class Tag = void> struct get_completion_domain_t;

template <class Tag>
inline constexpr get_completion_scheduler_t<Tag> get_completion_scheduler{};
template <class Tag = void>
inline constexpr get_completion_domain_t<Tag> get_completion_domain{};

namespace detail {

template <class, class T> struct dependent_type {
  using type = T;
};
template <class Dependent, class T>
using dependent_t = typename dependent_type<Dependent, T>::type;

template <class Tag>
concept completion_tag =
    std::same_as<Tag, set_value_t> || std::same_as<Tag, set_error_t> ||
    std::same_as<Tag, set_stopped_t>;

template <class S, class... Es>
concept scheduler_delegates =
    requires(const std::remove_reference_t<S> &resource, Es &&...environments) {
      try_query(resource, get_completion_scheduler<dependent_t<S, set_value_t>>,
                std::forward<Es>(environments)...);
    };

template <class S, class... Es>
using scheduler_delegate_t =
    decltype(try_query(std::declval<const std::remove_reference_t<S> &>(),
                       get_completion_scheduler<dependent_t<S, set_value_t>>,
                       std::declval<Es>()...));

template <class S, class... Es> consteval auto completion_scheduler_type() {
  if constexpr (!scheduler_delegates<S, Es...>) {
    return std::type_identity<S>{};
  } else {
    using Next = scheduler_delegate_t<S, Es...>;
    if constexpr (std::same_as<std::remove_cvref_t<S>,
                               std::remove_cvref_t<Next>>) {
      if constexpr (std::same_as<S, Next>) {
        return std::type_identity<S>{};
      } else {
        return std::type_identity<std::remove_cvref_t<S>>{};
      }
    } else {
      return completion_scheduler_type<Next, Es...>();
    }
  }
}

template <class S, class... Es>
using completion_scheduler_result_t =
    typename decltype(completion_scheduler_type<S, Es...>())::type;

// A route snapshot must own its final scheduler before a temporary
// delegate expires. Ordinary queries retain their reference semantics.
template <class S, bool Snapshot, class... Es>
constexpr auto resolve_completion_scheduler(S &&resource,
                                            Es &&...environments) noexcept
    -> std::conditional_t<
        Snapshot, std::remove_cvref_t<completion_scheduler_result_t<S, Es...>>,
        completion_scheduler_result_t<S, Es...>> {
  if constexpr (!scheduler_delegates<S, Es...>) {
    return std::forward<S>(resource);
  } else {
    using Next = scheduler_delegate_t<S, Es...>;

    constexpr const auto &query =
        get_completion_scheduler<dependent_t<S, set_value_t>>;

    static_assert(noexcept(
        try_query(resource, query, std::forward<Es>(environments)...)));
    if constexpr (std::same_as<std::remove_cvref_t<S>,
                               std::remove_cvref_t<Next>>) {
      auto &&next =
          try_query(resource, query, std::forward<Es>(environments)...);
      if (resource == next) {
        return std::forward<S>(resource);
      }
      if constexpr (std::same_as<S, Next>) {
        return resolve_completion_scheduler<Next, Snapshot>(
            std::forward<Next>(next), std::forward<Es>(environments)...);
      } else {
        using Result = completion_scheduler_result_t<S, Es...>;

        return resolve_completion_scheduler<Result, Snapshot>(
            Result(std::forward<Next>(next)),
            std::forward<Es>(environments)...);
      }
    } else {
      return resolve_completion_scheduler<Next, Snapshot>(
          try_query(resource, query, std::forward<Es>(environments)...),
          std::forward<Es>(environments)...);
    }
  }
}

// A bounded binding may reject or stop inline before a worker can run.
// Do not infer either a worker or its domain for those completions.
// This is a conservative departure from N5050 while LWG 4657 is open.
template <class S> inline constexpr bool inline_rejection = false;

template <class Q, class Tag>
inline constexpr bool permits_completion_fallback =
    std::same_as<Tag, set_value_t> || !inline_rejection<Q>;

template <class Q, class Tag, class... Es>
concept queries_completion =
    requires(const Q &attributes, Es &&...environments) {
      try_query(attributes, get_completion_scheduler<Tag>,
                std::forward<Es>(environments)...);
    };

template <class Env, class Policy> struct completion_attrs;

template <class Attr>
inline constexpr bool projects_completion_environment = false;

template <class Env, class Policy>
inline constexpr bool
    projects_completion_environment<completion_attrs<Env, Policy>> = true;

template <class Env>
inline constexpr bool projects_completion_environment<forwarding_env<Env>> =
    projects_completion_environment<std::remove_cvref_t<Env>>;

template <class... Attrs, class Query, class Fn, class... E>
constexpr decltype(auto)
with_completion_environments(const env<Attrs...> &attributes,
                             const Query &query, Fn &&fn,
                             E &&...environments) noexcept;

template <class Attr, class Query, class Fn, class... E>
constexpr decltype(auto)
with_completion_environments(const Attr &attributes, const Query &query,
                             Fn &&fn, E &&...environments) noexcept {
  // Keep intermediate environments alive through scheduler delegation.
  if constexpr (!projects_completion_environment<std::remove_cvref_t<Attr>>) {
    return std::forward<Fn>(fn)(std::forward<E>(environments)...);
  } else if constexpr (requires {
                         attributes.with_projected_completion_environments(
                             query, std::forward<Fn>(fn),
                             std::forward<E>(environments)...);
                       }) {
    return attributes.with_projected_completion_environments(
        query, std::forward<Fn>(fn), std::forward<E>(environments)...);
  } else {
    return std::forward<Fn>(fn)(
        forwarding_env<E &&>{std::forward<E>(environments)}...);
  }
}

template <class Attr, class Query, class Fn, class... E>
constexpr decltype(auto)
with_completion_environments(const forwarding_env<Attr> &attributes,
                             const Query &query, Fn &&fn,
                             E &&...environments) noexcept {
  return with_completion_environments(attributes.environment, query,
                                      std::forward<Fn>(fn),
                                      std::forward<E>(environments)...);
}

template <class... Attrs, class Query, class Fn, class... E>
constexpr decltype(auto)
with_completion_environments(const env<Attrs...> &attributes,
                             const Query &query, Fn &&fn,
                             E &&...environments) noexcept {
  // Follow the same member that TRY-QUERY selected for the complete pack.
  if constexpr (has_query<env<Attrs...>, Query, E...>) {
    return with_completion_environments(
        joined_env_access::select<Query, E...>(attributes), query,
        std::forward<Fn>(fn), std::forward<E>(environments)...);
  } else if constexpr (has_query<env<Attrs...>, Query>) {
    return with_completion_environments(
        joined_env_access::select<Query>(attributes), query,
        std::forward<Fn>(fn), std::forward<E>(environments)...);
  } else {
    return std::forward<Fn>(fn)(std::forward<E>(environments)...);
  }
}

template <class Tag, bool Snapshot, class Q, class... Es>
constexpr decltype(auto)
read_completion_scheduler(Q &&attributes, Es &&...environments) noexcept(
    queries_completion<Q, Tag, Es...> ||
    std::is_nothrow_constructible_v<std::remove_cvref_t<Q>, Q>) {
  if constexpr (queries_completion<Q, Tag, Es...>) {
    static_assert(
        noexcept(detail::try_query(attributes, get_completion_scheduler<Tag>,
                                   std::forward<Es>(environments)...)));

    using Initial =
        decltype(detail::try_query(attributes, get_completion_scheduler<Tag>,
                                   std::forward<Es>(environments)...));

    auto &&initial =
        detail::try_query(attributes, get_completion_scheduler<Tag>,
                          std::forward<Es>(environments)...);

    return detail::with_completion_environments(
        std::as_const(attributes), get_completion_scheduler<Tag>,
        [&]<class... Projected>(
            Projected &&...projected) noexcept -> decltype(auto) {
          using Result = completion_scheduler_result_t<Initial, Projected...>;

          static_assert(scheduler<Result>);

          return detail::resolve_completion_scheduler<Initial, Snapshot>(
              std::forward<Initial>(initial),
              std::forward<Projected>(projected)...);
        },
        std::forward<Es>(environments)...);
  } else {
    return auto(std::forward<Q>(attributes));
  }
}

} // namespace detail

template <class Tag> struct get_completion_scheduler_t : forwarding_query_t {
  template <class Q, class... Es>
    requires detail::completion_tag<Tag> &&
             (detail::queries_completion<Q, Tag, Es...> ||
              (scheduler<Q> && sizeof...(Es) != 0 &&
               detail::permits_completion_fallback<std::remove_cvref_t<Q>,
                                                   Tag>))
  constexpr decltype(auto) operator()(Q &&attributes,
                                      Es &&...environments) const
      noexcept(detail::queries_completion<Q, Tag, Es...> ||
               std::is_nothrow_constructible_v<std::remove_cvref_t<Q>, Q>) {
    return detail::read_completion_scheduler<Tag, false>(
        std::forward<Q>(attributes), std::forward<Es>(environments)...);
  }
};

template <class Tag> struct get_completion_domain_t : forwarding_query_t {
private:
  template <class Q, class... Es>
  static consteval auto scheduler_domain_type() {
    using Attributes = const std::remove_reference_t<Q> &;
    if constexpr (detail::queries_completion<Q, Tag, Es...> ||
                  (scheduler<Q> && sizeof...(Es) != 0 &&
                   detail::permits_completion_fallback<std::remove_cvref_t<Q>,
                                                       Tag>)) {
      using Scheduler = decltype(get_completion_scheduler<Tag>(
          std::declval<Q>(), std::declval<Es>()...));

      auto domain_of = []<class... Projected>(Projected &&...) noexcept {
        if constexpr (requires {
                        detail::try_query(
                            std::declval<Scheduler>(),
                            get_completion_domain<
                                detail::dependent_t<Q, set_value_t>>,
                            std::declval<Projected>()...);
                      }) {
          return std::type_identity<decltype(detail::try_query(
              std::declval<Scheduler>(),
              get_completion_domain<detail::dependent_t<Q, set_value_t>>,
              std::declval<Projected>()...))>{};
        } else {
          return std::type_identity<void>{};
        }
      };

      return decltype(detail::with_completion_environments(
          std::declval<Attributes>(), get_completion_scheduler<Tag>, domain_of,
          std::declval<Es>()...)){};
    } else {
      return std::type_identity<void>{};
    }
  }

  template <class Q, class... Es> static consteval auto domain_type() {
    using Attributes = const std::remove_reference_t<Q> &;
    if constexpr (requires {
                    detail::try_query(std::declval<Attributes>(),
                                      get_completion_domain<Tag>,
                                      std::declval<Es>()...);
                  }) {
      return std::type_identity<decltype(detail::try_query(
          std::declval<Attributes>(), get_completion_domain<Tag>,
          std::declval<Es>()...))>{};
    } else if constexpr (std::same_as<Tag, void>) {
      if constexpr (requires {
                      get_completion_domain<
                          detail::dependent_t<Q, set_value_t>>(
                          std::declval<Q>(), std::declval<Es>()...);
                    }) {
        return std::type_identity<
            decltype(get_completion_domain<detail::dependent_t<Q, set_value_t>>(
                std::declval<Q>(), std::declval<Es>()...))>{};
      } else {
        return std::type_identity<void>{};
      }
    } else if constexpr (!std::same_as<typename decltype(scheduler_domain_type<
                                                         Q, Es...>())::type,
                                       void>) {
      return scheduler_domain_type<Q, Es...>();
    } else if constexpr (scheduler<Q> && sizeof...(Es) != 0 &&
                         detail::permits_completion_fallback<
                             std::remove_cvref_t<Q>, Tag>) {
      return std::type_identity<default_domain>{};
    } else {
      return std::type_identity<void>{};
    }
  }

public:
  template <class Q, class... Es>
    requires(std::same_as<Tag, void> || detail::completion_tag<Tag>) &&
            (!std::same_as<void,
                           typename decltype(domain_type<Q, Es...>())::type>)
  constexpr auto operator()(Q &&, Es &&...) const noexcept ->
      typename decltype(domain_type<Q, Es...>())::type {
    using Domain = typename decltype(domain_type<Q, Es...>())::type;

    static_assert(std::is_nothrow_default_constructible_v<Domain>);

    return Domain();
  }
};

struct get_domain_t;
struct get_scheduler_t;

namespace detail {

template <class E> struct hide_scheduler {
  const E &environment;

  template <class Q, class... A>
    requires(!std::same_as<Q, get_scheduler_t>) &&
            (!std::same_as<Q, get_domain_t>) && has_query<E, Q, A...>
  constexpr decltype(auto) query(const Q &q, A &&...args) const
      noexcept(noexcept(environment.query(q, std::forward<A>(args)...))) {
    return environment.query(q, std::forward<A>(args)...);
  }
};

template <class E, class Query>
concept has_scheduler = requires(const E &environment, const Query &query) {
  { environment.query(query) } noexcept -> scheduler;
};

template <class E, class Query>
concept has_resolved_scheduler =
    requires(const E &environment, const Query &query) {
      get_completion_scheduler<set_value_t>(environment.query(query),
                                            hide_scheduler<E>{environment});
    };

template <class E, class Query>
concept has_explicit_current_scheduler =
    has_scheduler<E, Query> &&
    !permits_completion_fallback<
        std::remove_cvref_t<decltype(std::declval<const E &>().query(
            std::declval<const Query &>()))>,
        set_value_t>;

} // namespace detail

struct get_scheduler_t : forwarding_query_t {
  template <class E>
    requires(detail::has_resolved_scheduler<E, get_scheduler_t> ||
             detail::has_explicit_current_scheduler<E, get_scheduler_t>)
  constexpr decltype(auto) operator()(const E &environment) const noexcept;
};

struct get_start_scheduler_t : forwarding_query_t {
  template <class E>
    requires detail::has_scheduler<E, get_start_scheduler_t>
  constexpr decltype(auto) operator()(const E &environment) const noexcept;
};

struct get_delegation_scheduler_t : forwarding_query_t {
  template <class E>
    requires detail::has_scheduler<E, get_delegation_scheduler_t>
  constexpr decltype(auto) operator()(const E &environment) const noexcept;
};

inline constexpr get_scheduler_t get_scheduler{};
inline constexpr get_start_scheduler_t get_start_scheduler{};
inline constexpr get_delegation_scheduler_t get_delegation_scheduler{};

template <class E>
  requires(detail::has_resolved_scheduler<E, get_scheduler_t> ||
           detail::has_explicit_current_scheduler<E, get_scheduler_t>)
constexpr decltype(auto)
get_scheduler_t::operator()(const E &environment) const noexcept {
  static_assert(noexcept(environment.query(get_scheduler)));

  if constexpr (detail::has_resolved_scheduler<E, get_scheduler_t>) {
    return get_completion_scheduler<set_value_t>(
        environment.query(get_scheduler),
        detail::hide_scheduler<E>{environment});
  } else {
    // An explicit environment property can identify the current scheduler
    // even when that scheduler's own sender erases placement.
    return auto(environment.query(get_scheduler));
  }
}

template <class E>
  requires detail::has_scheduler<E, get_start_scheduler_t>
constexpr decltype(auto)
get_start_scheduler_t::operator()(const E &environment) const noexcept {
  return environment.query(get_start_scheduler);
}

template <class E>
  requires detail::has_scheduler<E, get_delegation_scheduler_t>
constexpr decltype(auto)
get_delegation_scheduler_t::operator()(const E &environment) const noexcept {
  return environment.query(get_delegation_scheduler);
}

struct get_domain_t : forwarding_query_t {
  template <class E> constexpr auto operator()(const E &) const noexcept;
};

inline constexpr get_domain_t get_domain{};

template <class E>
constexpr auto get_domain_t::operator()(const E &) const noexcept {
  if constexpr (requires(const E &environment) {
                  auto(environment.query(get_domain));
                }) {
    using Domain = decltype(auto(std::declval<const E &>().query(get_domain)));

    static_assert(std::is_nothrow_default_constructible_v<Domain>);

    return Domain();
  } else if constexpr (requires(const E &environment) {
                         get_completion_domain<set_value_t>(
                             get_scheduler(environment),
                             detail::hide_scheduler<E>{environment});
                       }) {
    using Domain = decltype(get_completion_domain<set_value_t>(
        get_scheduler(std::declval<const E &>()),
        detail::hide_scheduler<E>{std::declval<const E &>()}));

    return Domain();
  } else {
    return default_domain();
  }
}

} // namespace flow::execution
