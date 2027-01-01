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

template <class P, class L, class R> struct choose_branch {
  [[no_unique_address]] P pred;
  [[no_unique_address]] L left;
  [[no_unique_address]] R right;

  template <class A>
  using PredicateArg =
      const std::conditional_t<std::is_array_v<A> || std::is_function_v<A>,
                               std::decay_t<A>, A> &;

  template <class... A>
    requires std::predicate<P &&, PredicateArg<A>...>
  constexpr bool test(A &...values) noexcept(noexcept(bool(
      std::invoke(std::move(pred), static_cast<PredicateArg<A>>(values)...)))) {
    return bool(
        std::invoke(std::move(pred), static_cast<PredicateArg<A>>(values)...));
  }

  // The tuple holding a just sender's pack can move it even when the
  // initial capture was a nonthrowing copy from an lvalue.
  template <class... A>
  static constexpr bool safe_capture =
      ((std::is_nothrow_constructible_v<std::decay_t<A>, A> &&
        std::is_nothrow_move_constructible_v<std::decay_t<A>>) &&
       ...);

  // Use the decayed seed type even for arrays and explicit copies.
  template <class... A>
    requires decay_capture_possible<A...>
  static constexpr auto seed(A &&...args) noexcept(safe_capture<A...>)
      -> decltype(just(std::declval<std::decay_t<A>>()...)) {
    using Seed = decltype(just(std::declval<std::decay_t<A>>()...));

    return Seed{emplace_operation{[&]() noexcept(safe_capture<A...>) {
      return capture_pack<std::decay_t<A>...>{
          {std::decay_t<A>(std::forward<A>(args))}...};
    }}};
  }

  template <class F, class... A>
    requires requires(F &&f, A &&...args) {
      { std::forward<F>(f)(seed(std::forward<A>(args)...)) } -> sender;
    }
  static constexpr auto make(F &&f, A &&...args) noexcept(
      noexcept(auto(std::forward<F>(f)(seed(std::forward<A>(args)...))))) {
    return auto(std::forward<F>(f)(seed(std::forward<A>(args)...)));
  }
};

template <class Fn, class Child, class... A> struct branch_case {
  using Left =
      decltype(Fn::make(std::declval<Fn>().left, std::declval<A>()...));
  using Right =
      decltype(Fn::make(std::declval<Fn>().right, std::declval<A>()...));
  using alternatives = std::tuple<Left, Right>;

  template <class E> using Overlay = let_overlay<set_value_t, Child, E, A...>;
  template <class E>
  using Inner = env<const Overlay<E> &, let_parent_t<Overlay<E>, E>>;

  // Probe the same forwarding receiver used for delivery. A sender can
  // condition its connection on properties such as receiver storage.
  template <class S, class E> static consteval bool throws_connect() {
    using Probe = nested_let_receiver<signature_receiver<E>, Overlay<E>, S>;
    if constexpr (sender_to<S, Probe>)
      return !noexcept(
          execution::connect(std::declval<S>(), Probe{nullptr, nullptr}));
    else
      return true;
  }

  // Environment-free discovery must also cover potentially throwing
  // connections under a later receiver domain or allocator.
  template <class... E> static consteval bool may_throw() {
    return !noexcept(std::declval<Fn &>().test(std::declval<A &>()...)) ||
           !noexcept(Fn::make(std::declval<Fn>().left, std::declval<A>()...)) ||
           !noexcept(
               Fn::make(std::declval<Fn>().right, std::declval<A>()...)) ||
           sizeof...(E) == 0 ||
           ((throws_connect<Left, E>() || throws_connect<Right, E>()) || ...);
  }

  template <class... E> static consteval auto signatures() {
    auto merge = [](auto l, auto r) {
      using Setup = std::conditional_t<may_throw<E...>(), exception_signature,
                                       completion_signatures<>>;

      return merge_signatures<decltype(l), decltype(r), Setup>{};
    };
#if defined(FLOW_EXECUTION_CXX26_PACKS)
    return map_signature_queries(
        merge,
        []<class = void>() { return discover_signatures<Left, Inner<E>...>(); },
        []<class = void>() {
          return discover_signatures<Right, Inner<E>...>();
        });
#else
    return map_signatures(merge, discover_signatures<Left, Inner<E>...>(),
                          discover_signatures<Right, Inner<E>...>());
#endif
  }
};

template <class Fn, class Child, class... E> struct branch_signatures {
  template <class Tag, class... A>
  static consteval auto channel(Tag (*)(A...)) {
    if constexpr (!std::same_as<Tag, set_value_t>)
      return completion_signatures<Tag(A...)>{};
    else if constexpr (requires(Fn &fn, A &&...a) {
                         fn.test(a...);
                         Fn::make(std::move(fn.left), std::forward<A>(a)...);
                         Fn::make(std::move(fn.right), std::forward<A>(a)...);
                       })
      return branch_case<Fn, Child, A...>::template signatures<E...>();
    else
      return unavailable_signatures{};
  }

  template <class... Sigs>
  static consteval auto make(completion_signatures<Sigs...>) {
#if defined(FLOW_EXECUTION_CXX26_PACKS)
    return map_signature_queries(
        [](auto... sets) { return merge_signatures<decltype(sets)...>{}; },
        []<class = void>() {
          return channel(static_cast<Sigs *>(nullptr));
        }...);
#else
    return map_signatures(
        [](auto... sets) { return merge_signatures<decltype(sets)...>{}; },
        channel(static_cast<Sigs *>(nullptr))...);
#endif
  }
};

template <class Fn, class R, class Child>
class branch_operation : private let_receiver_storage<R> {
  template <class, class, class> friend struct let_predecessor_receiver;
  using E = env_of_t<R>;
  using Routing = let_routing<set_value_t, Child, E>;
  using SourceSigs =
      completion_signatures_of_t<Child, forwarded_environment<E>>;
  using Predecessor = let_predecessor_receiver<branch_operation, R, E>;
  using Initial = connect_result_t<Child, Predecessor>;

  template <class S, class... A>
  using Nested =
      nested_let_receiver<R, let_overlay<set_value_t, Child, E, A...>, S>;
  template <class S, class... A>
  using Operation = connect_result_t<S, Nested<S, A...>>;
  template <class... A>
  using Arms =
      types<Operation<typename branch_case<Fn, Child, A...>::Left, A...>,
            Operation<typename branch_case<Fn, Child, A...>::Right, A...>>;
  template <class... Lists>
  using Storage = rebind_t<
      variant_or_empty,
      typename concatenate<types<std::monostate, Initial>, Lists...>::type>;

  [[no_unique_address]] Fn fn_;
  [[no_unique_address]] typename Routing::template storage<SourceSigs> routes_;
  rebind_t<Storage, gather_t<set_value_t, Arms, SourceSigs>> active_;

  template <class F, class... A>
  using Selected = decltype(Fn::make(std::declval<F>(), std::declval<A>()...));

  template <class F, class... A>
  constexpr auto &connect_branch(F &&factory, A &&...args) noexcept(
      noexcept(Fn::make(std::forward<F>(factory), std::forward<A>(args)...)) &&
      noexcept(execution::connect(std::declval<Selected<F, A...>>(),
                                  Nested<Selected<F, A...>, A...>{nullptr,
                                                                  nullptr}))) {
    auto next = Fn::make(std::forward<F>(factory), std::forward<A>(args)...);

    using S = decltype(next);

    using Receiver = Nested<S, A...>;
    // Signatures only know the environment. Never let a sender that
    // inspects the concrete downstream type throw on a value-only path.
    static_assert(noexcept(execution::connect(std::declval<S>(),
                                              Receiver{nullptr, nullptr})) ||
                      branch_case<Fn, Child, A...>::template may_throw<E>(),
                  "Branch connect changes its exception contract for the "
                  "concrete receiver in the same environment");

    // End the predecessor even when variant could stage a temporary.
    // The projected environment lives outside the reused storage.
    active_.template emplace<std::monostate>();

    return active_.template emplace<Operation<S, A...>>(emplace_operation{[&] {
      return execution::connect(
          std::move(next),
          Receiver{&this->value, &routes_.template select<A...>()});
    }});
  }

public:
  using operation_state_concept = operation_state_tag;
  template <class Receiver, class F>
  constexpr branch_operation(
      Receiver &&receiver, F &&fn,
      Child &&source) noexcept(std::is_nothrow_constructible_v<R, Receiver> &&
                               noexcept(Fn(receiver_capture(
                                   std::forward<F>(fn),
                                   std::declval<const R &>()))) &&
                               noexcept(execution::connect(
                                   std::forward<Child>(source),
                                   Predecessor{nullptr})))
      : let_receiver_storage<R>(std::forward<Receiver>(receiver)),
        fn_(receiver_capture(std::forward<F>(fn), this->value)),
        routes_(source, forwarded_environment<E>{get_env(this->value)}),
        active_(std::in_place_type<Initial>, emplace_operation{[&] {
                  return execution::connect(std::forward<Child>(source),
                                            Predecessor{this});
                }}) {}

  branch_operation(branch_operation &&) = delete;
  constexpr void start() & noexcept {
    execution::start(std::get<Initial>(active_));
  }

  template <class Channel, class... A>
  constexpr void complete(Channel signal, A &&...args) noexcept {
    if constexpr (!declared_completion<Child, forwarded_environment<E>,
                                       branch_operation, Channel, A...>) {
      return;
    } else if constexpr (!std::same_as<Channel, set_value_t>) {
      signal(std::move(this->value), std::forward<A>(args)...);
    } else {
      auto run = [&] {
        if (fn_.test(args...))
          execution::start(
              connect_branch(std::move(fn_.left), std::forward<A>(args)...));
        else
          execution::start(
              connect_branch(std::move(fn_.right), std::forward<A>(args)...));
      };
      if constexpr (branch_case<Fn, Child, A...>::template may_throw<E>()) {
        try {
          run();
        } catch (...) {
          execution::set_error(std::move(this->value),
                               std::current_exception());
        }
      } else {
        run();
      }
    }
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
      using Next = branch_case<Fn, Child &&, A...>;

      using Inner = typename Next::template Inner<E>;
      // Factory and connect can throw before any branch starts.
      using Setup = std::conditional_t<
          Next::template may_throw<E>() &&
              std::same_as<Out, set_error_t(std::exception_ptr)>,
          types<Key>, types<>>;

      return typename concatenate<
          Setup, decltype(arm<Out, Inner, Key, Next, 0>()),
          decltype(arm<Out, Inner, Key, Next, 1>())>::type{};
    }
  }

  template <class Out, class E, class... In>
  static consteval auto inputs(completion_signatures<In...> sigs) {
    using Branch = branch_signatures<Fn, Child &&, E>;
    if constexpr (preserves_child_route<Child,
                                        forwarded_environment<const E &>>() &&
                  valid_signatures<decltype(Branch::make(sigs))>) {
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
  template <class Self, class... E> static consteval auto signatures() {
    using Child = detail::expression_child_t<Self>;

    using Fn = std::remove_cvref_t<detail::expression_data_t<Self>>;

    return detail::map_signatures(
        [](auto child) {
          return detail::branch_signatures<Fn, Child, E...>::make(child);
        },
        detail::discover_signatures<Child,
                                    detail::forwarded_environment<E>...>());
  }

  template <class Self, class R>
  using operation = detail::branch_operation<
      std::remove_cvref_t<detail::expression_data_t<Self>>,
      std::remove_cvref_t<R>, detail::expression_child_t<Self>>;

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(noexcept(
      operation<Self, R>{std::forward<R>(receiver),
                         std::forward_like<Self>(self.template get<0>()),
                         std::forward_like<Self>(self.template get<1>())})) {
    return operation<Self, R>{std::forward<R>(receiver),
                              std::forward_like<Self>(self.template get<0>()),
                              std::forward_like<Self>(self.template get<1>())};
  }

  template <sender S, detail::movable_value P, detail::movable_value L,
            detail::movable_value R>
  constexpr auto operator()(S &&source, P &&p, L &&l, R &&r) const
      noexcept(noexcept(detail::make_sender<if_then_else_t>(
          detail::choose_branch<std::decay_t<P>, std::decay_t<L>,
                                std::decay_t<R>>{
              std::forward<P>(p), std::forward<L>(l), std::forward<R>(r)},
          std::forward<S>(source)))) {
    using Fn = detail::choose_branch<std::decay_t<P>, std::decay_t<L>,
                                     std::decay_t<R>>;

    return detail::make_sender<if_then_else_t>(
        Fn{std::forward<P>(p), std::forward<L>(l), std::forward<R>(r)},
        std::forward<S>(source));
  }

  template <detail::movable_value P, detail::movable_value L,
            detail::movable_value R>
  constexpr auto operator()(P &&p, L &&l, R &&r) const
      noexcept(noexcept(detail::bind_adaptor<if_then_else_t>(
          std::forward<P>(p), std::forward<L>(l), std::forward<R>(r)))) {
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
