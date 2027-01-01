#pragma once

#include <flow/detail/execution/transitions.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution {
struct if_then_else_t;

namespace detail {

// The outer let operation owns the captured arguments, receiver and overlay.
// Index-based construction also handles identical alternatives and immovable
// operation states. Neither connect nor start touches the unselected sender.
template <class L, class R> struct branch_sender {
  using sender_concept = sender_tag;
  using alternatives = std::tuple<L, R>;
  std::variant<L, R> selected;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    auto merge = [](auto l, auto r) {
      return merge_signatures<decltype(l), decltype(r)>{};
    };
#if defined(FLOW_EXECUTION_CXX26_PACKS)
    return map_signature_queries(
        merge, []<class = void>() { return discover_signatures<L, E...>(); },
        []<class = void>() { return discover_signatures<R, E...>(); });
#else
    return map_signatures(merge, discover_signatures<L, E...>(),
                          discover_signatures<R, E...>());
#endif
  }

  template <class Rec> struct operation {
    using operation_state_concept = operation_state_tag;
    std::variant<connect_result_t<L, Rec>, connect_result_t<R, Rec>> active;

    template <std::size_t I>
    operation(std::in_place_index_t<I> index, branch_sender &&s, Rec &&r)
        : active(index, emplace_operation{[&] {
                   return execution::connect(std::get<I>(std::move(s.selected)),
                                             std::move(r));
                 }}) {}

    void start() & noexcept {
      if (active.index() == 0)
        execution::start(std::get<0>(active));
      else
        execution::start(std::get<1>(active));
    }
  };

  template <receiver Rec> auto connect(Rec r) && -> operation<Rec> {
    if (selected.index() == 0)
      return {std::in_place_index<0>, std::move(*this), std::move(r)};

    return {std::in_place_index<1>, std::move(*this), std::move(r)};
  }
};

template <class P, class L, class R> struct choose_branch {
  [[no_unique_address]] P pred;
  [[no_unique_address]] L left;
  [[no_unique_address]] R right;

  template <class... A> using seed = decltype(just(std::declval<A &&>()...));

  template <class F, class... A>
  using result = std::decay_t<std::invoke_result_t<F, seed<A...>>>;

  template <class... A>
    requires std::predicate<P &&, const A &...> &&
             std::invocable<L, seed<A...>> && std::invocable<R, seed<A...>> &&
             sender<std::invoke_result_t<L, seed<A...>>> &&
             sender<std::invoke_result_t<R, seed<A...>>>
  auto operator()(A &...values) && {
    using Next = branch_sender<result<L, A...>, result<R, A...>>;
    if (std::invoke(std::move(pred), std::as_const(values)...))
      return Next{decltype(Next::selected){
          std::in_place_index<0>,
          std::invoke(std::move(left), just(std::move(values)...))}};

    return Next{decltype(Next::selected){
        std::in_place_index<1>,
        std::invoke(std::move(right), just(std::move(values)...))}};
  }
};

// Only a known terminal continues_on owns an inspectable destination.
// No invocation of a closure or predicate during attribute discovery.
template <class T> struct branch_destination {
  static constexpr unknown_site read(const T &) noexcept { return {}; }
};

template <snapshot_scheduler S>
struct branch_destination<bound_adaptor<continues_on_t, S>> {
  static constexpr S read(const bound_adaptor<continues_on_t, S> &c) noexcept {
    return std::get<0>(c.data_);
  }
};

template <class L, class R> struct branch_destination<composed_closure<L, R>> {
  static constexpr auto read(const composed_closure<L, R> &c) noexcept {
    return branch_destination<R>::read(c.right_);
  }
};

template <std::size_t I> struct branch_exit {};

// Invert one output signature at a time. Never equate two independent
// destination objects on the strength of a common scheduler type.
template <class Child, class Fn, class Destinations> struct branch_map {
  template <class Out, class E, class Key, class Nested, std::size_t I>
  static consteval auto arm() {
    using S = std::tuple_element_t<I, typename Nested::alternatives>;

    using Sch = std::tuple_element_t<I, Destinations>;

    using Result = completion_signatures_of_t<S, E>;
    if constexpr (!terminal_paths<Key,
                                  Result>::template contains_signature<Out>)
      return types<>{};
    else if constexpr (!route_transform<S, E, S>)
      return types<unknown_site>{};
    else if constexpr (completes_inline<S, E>() &&
                       preserves_child_route<S, E>())
      return types<Key>{};
    // Exact queries bypass scheduler delegation. Only use the stored
    // destination for a known fixed point or a non-delegating scheduler.
    else if constexpr (snapshot_scheduler<Sch> &&
                       (std::same_as<Sch, run_loop_scheduler> ||
                        !scheduler_delegates<Sch, const E &>) &&
                       std::same_as<typename signature_parts<Out>::tag,
                                    set_value_t> &&
                       std::same_as<sender_tag_t<S>, continues_on_t> &&
                       requires(const S &s, const E &e) {
                         {
                           get_completion_scheduler<set_value_t>(get_env(s), e)
                         } noexcept -> std::same_as<Sch>;
                       })
      return types<branch_exit<I>>{};
    else
      return types<unknown_site>{};
  }

  template <class Out, class E, class Tag, class... A>
  static consteval auto path(Tag (*)(A...)) {
    using Key = Tag(std::decay_t<A>...);
    if constexpr (!std::same_as<Tag, set_value_t>)
      return std::conditional_t<std::same_as<Out, Key>, types<Key>, types<>>{};
    else {
      using Overlay = let_overlay<set_value_t, Child &&, E, A...>;

      using Inner = env<const Overlay &, let_parent_t<Overlay, E>>;

      using Next = std::invoke_result_t<Fn, std::decay_t<A> &...>;
      // Factory and connect can throw before any branch starts.
      using Setup =
          std::conditional_t<std::same_as<Out, set_error_t(std::exception_ptr)>,
                             types<Key>, types<>>;
      if constexpr (route_transform<Next, Inner, Next>)
        return typename concatenate<
            Setup, decltype(arm<Out, Inner, Key, Next, 0>()),
            decltype(arm<Out, Inner, Key, Next, 1>())>::type{};
      else
        return types<unknown_site>{};
    }
  }

  template <class Out, class E, class... In>
  static consteval auto inputs(completion_signatures<In...> sigs) {
    using Let = let_signature<set_value_t, Fn, Child &&, E>;
    if constexpr (preserves_child_route<Child,
                                        forwarded_environment<const E &>>() &&
                  valid_signatures<decltype(Let::make(sigs))>) {
      using Paths = typename concatenate<decltype(path<Out, E>(
          static_cast<In *>(nullptr)))...>::type;

      return route_inputs<typename unique_list<Paths>::type>{};
    } else
      return route_inputs<types<unknown_site>>{};
  }
};

template <class Self, class Child, class Fn, class D>
struct branch_attrs : forwarding_env<env_of_t<Child>> {
  D destinations;
  // Resolve the outer domain independently of the conditional value route.
  template <class E>
  constexpr default_domain query(get_completion_domain_t<>,
                                 const E &) const noexcept {
    return {};
  }
  using Base = inverse_placement<Child, branch_map<Child, Fn, D>>;

  template <class E, class... Out> static consteval auto sites() {
    // An empty inverse for one key must not disappear into another key's proof.
    if constexpr (uniform_route_transform<Self, E, Self> &&
                  (!std::same_as<decltype(Base::template sources<Out, E>()),
                                 route_inputs<types<>>> &&
                   ...))
      return Base::combine(Base::template sources<Out, E>()...);
    else
      return route_inputs<types<unknown_site>>{};
  }

  template <std::size_t I, class E>
  constexpr auto read(route_inputs<types<branch_exit<I>>>,
                      const E &) const noexcept {
    return std::get<I>(destinations);
  }

  template <class... K, class E>
    requires((!std::same_as<K, branch_exit<0>> &&
              !std::same_as<K, branch_exit<1>>) &&
             ...) &&
            requires(const env_of_t<Child> &a, const E &e) {
              Base::read(Base::template select<env_of_t<Child>, E>(
                             route_inputs<types<K...>>{}),
                         a, e);
            }
  constexpr auto read(route_inputs<types<K...>> keys,
                      const E &e) const noexcept {
    return Base::read(Base::template select<env_of_t<Child>, E>(keys),
                      this->environment, e);
  }

  template <class... Out, class E>
    requires requires(const branch_attrs &a, const E &e) {
      a.read(sites<E, Out...>(), e);
    }
  constexpr auto shared_scheduler(shared_route<Out...>,
                                  const E &e) const noexcept {
    return read(sites<E, Out...>(), e);
  }

  template <class Out, class E>
    requires requires(const branch_attrs &a, const E &e) {
      a.read(sites<E, Out>(), e);
    }
  constexpr auto query(signature_scheduler_t<Out>, const E &e) const noexcept {
    return read(sites<E, Out>(), e);
  }

  template <class Out, class E>
    requires(!requires(const branch_attrs &a, const E &e) {
      a.read(sites<E, Out>(), e);
    } && input_conflict<decltype(sites<E, Out>()), env_of_t<Child>,
                        forwarded_environment<const E &>>())
  constexpr std::true_type query(route_conflict<Out>,
                                 const E &) const noexcept {
    return {};
  }

  template <class E, class... Out>
  constexpr auto channel(types<Out...>, const E &e) const noexcept
      -> decltype(shared_scheduler(shared_route<Out...>{}, e)) {
    return shared_scheduler(shared_route<Out...>{}, e);
  }

  template <class Tag, class E>
    requires(uniform_completion_signatures<Self, E>()) &&
            requires(const branch_attrs &a, const E &e) {
              a.channel(
                  channel_keys<Tag, completion_signatures_of_t<Self, E>>{}, e);
            }
  constexpr auto query(get_completion_scheduler_t<Tag>,
                       const E &e) const noexcept {
    return channel(channel_keys<Tag, completion_signatures_of_t<Self, E>>{}, e);
  }

  template <forwarding_query_type Q, class... E>
    requires(!completion_query<Q>) && has_query<env_of_t<Child>, Q, E...>
  constexpr decltype(auto) query(const Q &q, E &&...e) const noexcept(noexcept(
      std::as_const(this->environment).query(q, std::forward<E>(e)...))) {
    return std::as_const(this->environment).query(q, std::forward<E>(e)...);
  }
};

} // namespace detail

struct if_then_else_t : detail::let_adaptor<if_then_else_t, set_value_t> {
  template <sender S, detail::movable_value P, detail::movable_value L,
            detail::movable_value R>
  constexpr auto operator()(S &&source, P &&p, L &&l, R &&r) const {
    using Fn = detail::choose_branch<std::decay_t<P>, std::decay_t<L>,
                                     std::decay_t<R>>;

    return detail::make_sender<if_then_else_t>(
        Fn{std::forward<P>(p), std::forward<L>(l), std::forward<R>(r)},
        std::forward<S>(source));
  }

  template <detail::movable_value P, detail::movable_value L,
            detail::movable_value R>
  constexpr auto operator()(P &&p, L &&l, R &&r) const {
    return detail::bind_adaptor<if_then_else_t>(
        std::forward<P>(p), std::forward<L>(l), std::forward<R>(r));
  }

  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Child = std::remove_cvref_t<detail::expression_child_t<const Self &>>;

    const auto &fn = self.template get<0>();
    auto d = std::tuple{
        detail::branch_destination<decltype(fn.left)>::read(fn.left),
        detail::branch_destination<decltype(fn.right)>::read(fn.right)};

    return detail::branch_attrs<Self, Child, std::remove_cvref_t<decltype(fn)>,
                                decltype(d)>{{get_env(self.template get<1>())},
                                             std::move(d)};
  }
};

inline constexpr if_then_else_t if_then_else{};
} // namespace flow::execution
