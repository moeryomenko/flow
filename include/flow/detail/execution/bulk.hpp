#pragma once

#include <flow/detail/execution/algorithms.hpp>

#include <concepts>
#include <execution>
#include <functional>
#include <type_traits>
#include <utility>

namespace flow::execution {

struct bulk_chunked_t;

namespace detail {

enum class bulk_form { indexed, chunked, unchunked };

template <class E> inline constexpr bool empty_bulk_attributes = false;
template <class... E>
inline constexpr bool empty_bulk_attributes<env<E...>> =
    (empty_bulk_attributes<std::remove_cvref_t<E>> && ...);
template <class E>
inline constexpr bool empty_bulk_attributes<forwarding_env<E>> =
    empty_bulk_attributes<std::remove_cvref_t<E>>;

template <class Child> struct bulk_value_placement {
  template <class Channel, class... E> static consteval bool forwards() {
    return std::same_as<Channel, set_value_t> &&
           child_channel_can_be_present<Channel, Child,
                                        forwarded_environment<E>...>();
  }
};

template <class E, class Policy>
inline constexpr bool empty_bulk_attributes<completion_attrs<E, Policy>> =
    empty_bulk_attributes<std::remove_cvref_t<E>>;

template <class P>
concept execution_policy = std::is_execution_policy_v<std::remove_cvref_t<P>>;

template <class F>
concept bulk_function =
    movable_value<F> && std::copy_constructible<std::decay_t<F>>;

template <class P>
using policy_storage =
    std::conditional_t<std::copy_constructible<std::remove_cvref_t<P>>,
                       std::remove_cvref_t<P>, const std::remove_cvref_t<P> &>;

template <class P, class N, class F> struct bulk_data {
  using shape_type = N;
  using function_type = F;

  [[no_unique_address]] P policy;
  N shape;
  [[no_unique_address]] F function;
};

template <class P, class N, class F>
using bulk_data_for = bulk_data<policy_storage<P>, N, std::decay_t<F>>;

template <bulk_form Form, class Data, class... A>
using bulk_invocation = std::conditional_t<
    Form == bulk_form::chunked,
    std::is_invocable<typename Data::function_type &, typename Data::shape_type,
                      typename Data::shape_type, A &...>,
    std::is_invocable<typename Data::function_type &, typename Data::shape_type,
                      A &...>>;

template <bulk_form Form, class Data, class... A>
using nothrow_bulk_invocation = std::conditional_t<
    Form == bulk_form::chunked,
    std::is_nothrow_invocable<typename Data::function_type &,
                              typename Data::shape_type,
                              typename Data::shape_type, A &...>,
    std::is_nothrow_invocable<typename Data::function_type &,
                              typename Data::shape_type, A &...>>;

template <bulk_form Form, class Data, class Sig> struct bulk_signature {
  using type = completion_signatures<Sig>;
};

template <bulk_form Form, class Data, class... A>
struct bulk_signature<Form, Data, set_value_t(A...)> {};

template <bulk_form Form, class Data, class... A>
  requires bulk_invocation<Form, Data, A...>::value
struct bulk_signature<Form, Data, set_value_t(A...)> {
  using type = merge_signatures<
      completion_signatures<set_value_t(A...)>,
      std::conditional_t<nothrow_bulk_invocation<Form, Data, A...>::value,
                         completion_signatures<>, exception_signature>>;
};

template <bulk_form Form, class Data, class... Sigs>
consteval auto bulk_signatures(completion_signatures<Sigs...>) {
  if constexpr ((requires {
                  typename bulk_signature<Form, Data, Sigs>::type;
                } && ...)) {
    return merge_signatures<
        typename bulk_signature<Form, Data, Sigs>::type...>{};
  } else {
    return unavailable_signatures{};
  }
}

template <class Sig> struct owned_bulk_signature {
  using type = Sig;
};

template <class... A> struct owned_bulk_signature<set_value_t(A...)> {
  using type = set_value_t(std::decay_t<A>...);
};

template <class... Sigs>
consteval auto owned_bulk_signatures(completion_signatures<Sigs...>) {
  return merge_signatures<
      completion_signatures<typename owned_bulk_signature<Sigs>::type>...>{};
}

template <bulk_form Form> struct bulk_policy : forwarding_policy {
  template <class R, class Data, class Channel, class... A>
  static constexpr void complete(unary_context<R, Data> &state, Channel channel,
                                 A &&...args) noexcept {
    if constexpr (std::same_as<Channel, set_value_t>) {
      auto work =
          [&] noexcept(nothrow_bulk_invocation<Form, Data, A...>::value) {
            using Shape = typename Data::shape_type;

            auto &function = state.data.function;
            const Shape shape = state.data.shape;
            if constexpr (Form == bulk_form::chunked) {
              if (shape > Shape{}) {
                std::invoke(function, Shape{}, Shape(shape), args...);
              }
            } else {
              for (Shape index{}; index < shape;
                   index = static_cast<Shape>(index + 1)) {
                std::invoke(function, Shape(index), args...);
              }
            }
          };
      if constexpr (noexcept(work())) {
        work();
      } else {
        try {
          work();
        } catch (...) {
          set_error(std::move(state.receiver), std::current_exception());
          return;
        }
      }
    }

    channel(std::move(state.receiver), std::forward<A>(args)...);
  }
};

template <class Tag> struct bind_bulk {
  template <sender S, movable_value Data>
  constexpr auto operator()(S &&source, Data &&data) const
      noexcept(noexcept(make_sender<Tag>(std::forward<Data>(data),
                                         std::forward<S>(source)))) {
    return make_sender<Tag>(std::forward<Data>(data), std::forward<S>(source));
  }
};

template <class Shape, class F> struct index_chunk;

template <class Tag, bulk_form Form, class Data, class Child>
struct bulk_inputs {
  using Original = sender_expression<Tag, Data, Child>;

  // Indexed bulk lowers to a chunked loop. A domain can instead select
  // a backend with ownership, rejection or cancellation paths of its own.
  template <class E> static consteval bool local_loop() {
    if constexpr (Form == bulk_form::indexed) {
      using N = typename Data::shape_type;

      using Chunk = index_chunk<N, typename Data::function_type>;

      using D =
          bulk_data_for<decltype((std::declval<Data &>().policy)), N, Chunk>;

      using Loop = sender_expression<bulk_chunked_t, D, Child>;

      return uniform_route_transform<Original, E, Loop>;
    } else {
      return uniform_route_transform<Original, E, Original>;
    }
  }

  template <class Out, class E, class... In>
  static consteval auto inputs(completion_signatures<In...> sigs) {
    if constexpr (local_loop<E>() &&
                  valid_signatures<decltype(bulk_signatures<Form, Data>(
                      sigs))>) {
      return matching_routes<
          Out,
          terminal_paths<typename decay_completion<In>::type,
                         typename bulk_signature<Form, Data, In>::type>...>{};
    } else {
      return route_inputs<types<unknown_site>>{};
    }
  }
};

template <class Tag, bulk_form Form, class Data, class Child>
struct bulk_placement
    : bulk_value_placement<Child>,
      inverse_placement<Child, bulk_inputs<Tag, Form, Data, Child>> {
  using dispatch = bulk_value_placement<Child>;
};

template <class Tag, bulk_form Form> struct bulk_adaptor {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<expression_child_t<const Self &>>;

    using Data = std::remove_cvref_t<expression_data_t<const Self &>>;

    return child_completion_attrs<
        guarded_placement<Self, bulk_placement<Tag, Form, Data, Child>>>(self);
  }

  template <sender S, execution_policy P, std::integral N, bulk_function F>
  constexpr auto operator()(S &&source, P &&policy, N shape, F &&function) const
      noexcept(noexcept(make_sender<Tag>(
          bulk_data_for<P, N, F>{std::forward<P>(policy), shape,
                                 std::forward<F>(function)},
          std::forward<S>(source)))) {
    return make_sender<Tag>(bulk_data_for<P, N, F>{std::forward<P>(policy),
                                                   shape,
                                                   std::forward<F>(function)},
                            std::forward<S>(source));
  }

  template <execution_policy P, std::integral N, bulk_function F>
  constexpr auto operator()(P &&policy, N shape, F &&function) const
      noexcept(noexcept(bind_adaptor<bind_bulk<Tag>>(bulk_data_for<P, N, F>{
          std::forward<P>(policy), shape, std::forward<F>(function)}))) {
    return bind_adaptor<bind_bulk<Tag>>(bulk_data_for<P, N, F>{
        std::forward<P>(policy), shape, std::forward<F>(function)});
  }

  template <class Self, class... E> static consteval auto signatures() {
    using Child = expression_child_t<Self>;

    using Data = std::remove_cvref_t<expression_data_t<Self>>;

    constexpr bool environment_selects_backend =
        sizeof...(E) == 0 &&
        !empty_bulk_attributes<std::remove_cvref_t<env_of_t<Child>>>;

    return map_signatures(
        [](auto child) {
          if constexpr (environment_selects_backend &&
                        !std::same_as<decltype(owned_bulk_signatures(child)),
                                      decltype(child)>) {
            // The environment can select forwarding or ownership of values.
            return dependent_signatures{};
          } else {
            auto answer = bulk_signatures<Form, Data>(child);
            if constexpr (!valid_signatures<decltype(answer)> ||
                          !environment_selects_backend) {
              return answer;
            } else if constexpr (count_signatures<set_value_t,
                                                  decltype(answer)> != 0) {
              return merge_signatures<decltype(answer), exception_signature,
                                      completion_signatures<set_stopped_t()>>{};
            } else {
              return answer;
            }
          }
        },
        discover_signatures<Child, forwarded_environment<E>...>());
  }

  template <class Self, receiver R>
    requires(Form != bulk_form::indexed)
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(connect_unary<bulk_policy<Form>>(std::forward<Self>(self),
                                                std::forward<R>(receiver)))) {
    return connect_unary<bulk_policy<Form>>(std::forward<Self>(self),
                                            std::forward<R>(receiver));
  }
};

template <class Shape, class F> struct index_chunk {
  [[no_unique_address]] F function;

  template <class... A>
    requires std::invocable<F &, Shape, A &...>
  constexpr void operator()(Shape begin, Shape end, A &...args) noexcept(
      std::is_nothrow_invocable_v<F &, Shape, A &...>) {
    for (Shape index = begin; index < end;
         index = static_cast<Shape>(index + 1)) {
      std::invoke(function, Shape(index), args...);
    }
  }
};

} // namespace detail

struct bulk_chunked_t
    : detail::bulk_adaptor<bulk_chunked_t, detail::bulk_form::chunked> {};
struct bulk_unchunked_t
    : detail::bulk_adaptor<bulk_unchunked_t, detail::bulk_form::unchunked> {};

inline constexpr bulk_chunked_t bulk_chunked{};
inline constexpr bulk_unchunked_t bulk_unchunked{};

struct bulk_t : detail::bulk_adaptor<bulk_t, detail::bulk_form::indexed> {
  template <sender S, class E,
            class Data = std::remove_cvref_t<detail::expression_data_t<S>>,
            class Chunk = detail::index_chunk<typename Data::shape_type,
                                              typename Data::function_type>>
    requires std::same_as<tag_of_t<S>, bulk_t>
  static constexpr auto
  transform_sender(set_value_t, S &&source, const E &) noexcept(
      std::is_nothrow_constructible_v<std::remove_cvref_t<S>, S> &&
      noexcept(bulk_chunked(
          std::declval<detail::expression_child_t<std::remove_cvref_t<S>>>(),
          std::declval<Data &>().policy, std::declval<Data &>().shape,
          Chunk{std::move(std::declval<Data &>().function)}))) {
    auto expression = std::forward<S>(source);
    auto &[policy, shape, function] = expression.template get<0>();

    return bulk_chunked(std::move(expression).template get<1>(), policy, shape,
                        Chunk{std::move(function)});
  }
};

template <class Data, class Child>
inline constexpr bool detail::known_route_lowering<
    set_value_t, detail::sender_expression<bulk_t, Data, Child>> = true;

inline constexpr bulk_t bulk{};

} // namespace flow::execution
