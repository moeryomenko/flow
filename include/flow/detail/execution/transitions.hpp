#pragma once

#include <flow/detail/execution/let.hpp>
#include <flow/detail/execution/loop.hpp>

#include <concepts>
#include <exception>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace flow::execution {

struct continues_on_t;

struct schedule_from_t {
  template <sender S>
  constexpr auto operator()(S &&source) const
      noexcept(noexcept(detail::make_sender<schedule_from_t>(
          std::monostate{}, std::forward<S>(source)))) {
    return detail::make_sender<schedule_from_t>(std::monostate{},
                                                std::forward<S>(source));
  }

  template <class Self, class... E> static consteval auto signatures() {
    return detail::discover_signatures<detail::expression_child_t<Self>,
                                       detail::forwarded_environment<E>...>();
  }

  template <class Self, receiver R>
  static constexpr auto connect(Self &&self, R &&receiver) noexcept(
      noexcept(detail::connect_unary<detail::forwarding_policy>(
          std::forward<Self>(self), std::forward<R>(receiver)))) {
    return detail::connect_unary<detail::forwarding_policy>(
        std::forward<Self>(self), std::forward<R>(receiver));
  }
};

inline constexpr schedule_from_t schedule_from{};

namespace detail {

template <class Sig> struct captured_completion;
template <class Tag, class... A> struct captured_completion<Tag(A...)> {
  using signature = typename decay_completion<Tag(A...)>::type;
  using packet = std::tuple<Tag, std::decay_t<A>...>;
  static constexpr bool nothrow =
      (std::is_nothrow_constructible_v<std::decay_t<A>, A> && ...);
};

template <class Sig> struct schedule_failure {
  using type = completion_signatures<Sig>;
};
template <class... A> struct schedule_failure<set_value_t(A...)> {
  using type = completion_signatures<>;
};

// A captured packet (including a capture exception) is replayed only
// after schedule value. Rejection goes directly to the receiver and can
// run on a different agent, even when both paths report the same error.
template <class Source, class Schedule> struct transfer_effects;

template <class... Sigs, class... Scheduled>
struct transfer_effects<completion_signatures<Sigs...>,
                        completion_signatures<Scheduled...>>
    : effect_table<
          terminal_paths<schedule_site<set_value_t>,
                         completion_signatures<
                             typename captured_completion<Sigs>::signature...>>,
          terminal_paths<
              schedule_site<set_value_t>,
              std::conditional_t<(captured_completion<Sigs>::nothrow && ...),
                                 completion_signatures<>, exception_signature>>,
          terminal_paths<
              schedule_site<typename signature_parts<Scheduled>::tag>,
              typename schedule_failure<Scheduled>::type>...> {};

template <class... Sigs, class... Scheduled>
consteval auto transfer_signatures(completion_signatures<Sigs...>,
                                   completion_signatures<Scheduled...>) {
  if constexpr ((decay_capture_signature<Sigs>::possible && ...) &&
                count_signatures<set_value_t,
                                 completion_signatures<Scheduled...>> == 1 &&
                (std::same_as<set_value_t(), Scheduled> || ...)) {
    return typename transfer_effects<
        completion_signatures<Sigs...>,
        completion_signatures<Scheduled...>>::signatures{};
  } else {
    return unavailable_signatures{};
  }
}

template <class Sigs> struct transfer_packets;
template <class... Sigs>
struct transfer_packets<completion_signatures<Sigs...>> {
  using type = std::conditional_t<
      (captured_completion<Sigs>::nothrow && ...),
      variant_or_empty<std::monostate,
                       typename captured_completion<Sigs>::packet...>,
      variant_or_empty<std::monostate,
                       typename captured_completion<Sigs>::packet...,
                       std::tuple<set_error_t, std::exception_ptr>>>;
};

template <class Sch>
inline constexpr bool uniform_transfer_stops =
    std::same_as<Sch, decltype(std::declval<run_loop &>().get_scheduler())>;

template <class Sch, class Child> struct transfer_attributes {
  Sch scheduler;

  using Self = sender_expression<continues_on_t, Sch, Child>;

  template <class... E> static consteval bool preserved() {
    // The no-environment query describes the stored destination. A
    // receiver can select a different transformation at connection.
    return (uniform_route_transform<Self, std::remove_cvref_t<E>, Self> && ...);
  }

  template <class... E>
    requires permits_completion_fallback<Sch, set_value_t> &&
             (child_channel_can_be_present<set_value_t, Child,
                                           forwarded_environment<E>...>()) &&
             (preserved<E...>())
  constexpr Sch query(get_completion_scheduler_t<set_value_t>,
                      E &&...) const noexcept {
    return scheduler;
  }

  template <class... E>
    requires(child_channel_can_be_present<set_value_t, Child,
                                          forwarded_environment<E>...>())
  constexpr auto query(get_completion_domain_t<set_value_t>,
                       E &&...environments) const noexcept
      -> decltype(get_completion_domain<set_value_t>(
          scheduler,
          forwarded_environment<E>{std::forward<E>(environments)}...)) {
    return get_completion_domain<set_value_t>(
        scheduler, forwarded_environment<E>{std::forward<E>(environments)}...);
  }

private:
  template <class S, class Fwd, bool ScheduleStops>
  static consteval bool category_uses_stop_route() {
    if constexpr (!sender<S>) {
      return true;
    } else if constexpr (!sender_in<S, Fwd>) {
      return false;
    } else if constexpr (ScheduleStops) {
      return !sends_stopped<S, Fwd> || uniform_transfer_stops<Sch>;
    } else {
      using Schedule = decltype(schedule(std::declval<Sch &>()));

      using Effects =
          transfer_effects<completion_signatures_of_t<S, Fwd>,
                           completion_signatures_of_t<Schedule, Fwd>>;

      return Effects::template uniform<set_stopped_t,
                                       schedule_site<set_value_t>>;
    }
  }

  template <class E, bool ScheduleStops>
  static consteval bool all_categories_use_stop_route() {
    using Fwd = forwarded_environment<E>;
    if constexpr (!requires { schedule(std::declval<Sch &>()); }) {
      return false;
    } else {
      using Scheduled = decltype(schedule(std::declval<Sch &>()));
      if constexpr (!sender_in<Scheduled, Fwd>) {
        return false;
      } else if constexpr (sends_stopped<Scheduled, Fwd> != ScheduleStops) {
        return false;
      } else {
        return (sender<Child &&> || sender<Child &> || sender<const Child &&> ||
                sender<const Child &>) &&
               category_uses_stop_route<Child &&, Fwd, ScheduleStops>() &&
               category_uses_stop_route<Child &, Fwd, ScheduleStops>() &&
               category_uses_stop_route<const Child &&, Fwd, ScheduleStops>() &&
               category_uses_stop_route<const Child &, Fwd, ScheduleStops>();
      }
    }
  }

  template <class E> static consteval bool uses_schedule_stop() {
    return all_categories_use_stop_route<E, true>();
  }

  template <class E> static consteval bool uses_captured_stop() {
    return all_categories_use_stop_route<E, false>();
  }

  template <class E>
  static constexpr bool has_explicit_schedule_stop =
      queries_completion<Sch, set_stopped_t, forwarded_environment<E>>;

  // Packet replay (including capture failure) and scheduling rejection
  // have different origins even though both can emit set_error.
  template <class Sig, class E> static consteval auto origins() {
    using Fwd = forwarded_environment<const E &>;

    using Scheduled = decltype(schedule(std::declval<Sch &>()));
    if constexpr (uniform_completion_signatures<Child, Fwd>() &&
                  sender_in<Scheduled, Fwd>) {
      using Effects =
          transfer_effects<completion_signatures_of_t<Child &&, Fwd>,
                           completion_signatures_of_t<Scheduled, Fwd>>;

      return typename Effects::template sites<Sig>{};
    } else {
      return route_inputs<types<>>{};
    }
  }

  template <class Sig, class E> static consteval auto origin() {
    using Sites = decltype(origins<Sig, E>());
    if constexpr (uniform_transfer_stops<Sch> &&
                  is_channel<set_stopped_t, Sig>) {
      return set_value_t{};
    } else if constexpr (requires { typename Sites::single; }) {
      using Site = typename Sites::single;
      if constexpr (std::same_as<Site, schedule_site<set_value_t>>)
        return set_value_t{};
      else if constexpr (std::same_as<Site, schedule_site<set_error_t>> &&
                         queries_completion<Sch, set_error_t,
                                            forwarded_environment<const E &>>)
        return set_error_t{};
    }
  }

public:
  template <class First, class... Rest, class E,
            class From = decltype(origin<First, E>())>
    requires(preserved<E>()) && (!std::is_void_v<From>) &&
            (std::same_as<From, decltype(origin<Rest, E>())> && ...) &&
            requires(const Sch &sch, const E &e) {
              {
                get_completion_scheduler<From>(
                    sch, forwarded_environment<const E &>{e})
              } noexcept -> snapshot_scheduler;
            }
  constexpr auto shared_scheduler(shared_route<First, Rest...>,
                                  const E &e) const noexcept {
    return detail::read_completion_scheduler<From, true>(
        scheduler, forwarded_environment<const E &>{e});
  }

  // The run_loop stop and replay paths both execute on its driver.
  template <class Sig, class E>
    requires(!preserved<E>() || ((is_channel<set_error_t, Sig> ||
                                  (is_channel<set_stopped_t, Sig> &&
                                   !uniform_transfer_stops<Sch>)) &&
                                 (decltype(origins<Sig, E>())::multiple)))
  constexpr std::true_type query(route_conflict<Sig>,
                                 const E &) const noexcept {
    return {};
  }

  template <class Error, class E>
    requires requires(const transfer_attributes &attrs, const E &e) {
      attrs.shared_scheduler(shared_route<set_error_t(Error)>{}, e);
    }
  constexpr auto query(signature_scheduler_t<set_error_t(Error)>,
                       const E &e) const noexcept {
    return shared_scheduler(shared_route<set_error_t(Error)>{}, e);
  }

  template <class E>
    requires(preserved<E>() && uses_schedule_stop<E>() &&
             has_explicit_schedule_stop<E>)
  constexpr decltype(auto) query(get_completion_scheduler_t<set_stopped_t>,
                                 E &&environment) const
      noexcept(noexcept(get_completion_scheduler<set_stopped_t>(
          scheduler, forwarded_environment<E>{std::forward<E>(environment)}))) {
    return get_completion_scheduler<set_stopped_t>(
        scheduler, forwarded_environment<E>{std::forward<E>(environment)});
  }

  template <class E>
    requires(preserved<E>() && uses_captured_stop<E>() &&
             requires(const Sch &sch, E &&environment) {
               get_completion_scheduler<set_value_t>(
                   sch, forwarded_environment<E>{std::forward<E>(environment)});
             })
  constexpr decltype(auto) query(get_completion_scheduler_t<set_stopped_t>,
                                 E &&environment) const noexcept {
    return get_completion_scheduler<set_value_t>(
        scheduler, forwarded_environment<E>{std::forward<E>(environment)});
  }

  template <class E>
    requires(uses_captured_stop<E>() ||
             (uses_schedule_stop<E>() &&
              (has_explicit_schedule_stop<E> ||
               requires(const Sch &sch, forwarded_environment<E> environment) {
                 try_query(sch, get_completion_domain<set_stopped_t>,
                           std::move(environment));
               })))
  constexpr auto query(get_completion_domain_t<set_stopped_t>,
                       E &&environment) const noexcept
      -> decltype(get_completion_domain<std::conditional_t<
                      uses_schedule_stop<E>(), set_stopped_t, set_value_t>>(
          scheduler, forwarded_environment<E>{std::forward<E>(environment)})) {
    using Channel =
        std::conditional_t<uses_schedule_stop<E>(), set_stopped_t, set_value_t>;

    return get_completion_domain<Channel>(
        scheduler, forwarded_environment<E>{std::forward<E>(environment)});
  }
};

template <class Sch, class Child>
inline constexpr bool
    projects_completion_environment<transfer_attributes<Sch, Child>> = true;

template <class Sch, class Child, completion_query Query>
inline constexpr bool
    permits_query_without_arguments<transfer_attributes<Sch, Child>, Query> =
        false;

template <class R, class Packet, class Effects> struct transfer_delivery {
  using receiver_concept = receiver_tag;

  R *receiver;
  Packet *packet;

  constexpr auto get_env() const noexcept {
    return forwarded_environment<env_of_t<R>>{execution::get_env(*receiver)};
  }

  constexpr void set_value() && noexcept {
    std::visit(
        [target = receiver](auto &result) noexcept {
          if constexpr (std::same_as<std::remove_cvref_t<decltype(result)>,
                                     std::monostate>) {
            std::terminate();
          } else {
            std::apply(
                [target](auto signal, auto &...result_datums) noexcept {
                  Effects::template emit<schedule_site<set_value_t>>(
                      signal, std::move(*target), std::move(result_datums)...);
                },
                result);
          }
        },
        *packet);
  }

  template <class E> constexpr void set_error(E &&error) && noexcept {
    Effects::template emit<schedule_site<set_error_t>>(
        execution::set_error, std::move(*receiver), std::forward<E>(error));
  }

  constexpr void set_stopped() && noexcept {
    Effects::template emit<schedule_site<set_stopped_t>>(execution::set_stopped,
                                                         std::move(*receiver));
  }
};

template <class R, class Sch, class Child>
class transfer_operation : private let_receiver_storage<R> {
  // get_env may be instantiated before transfer_operation is complete.
  template <class, class, class> friend struct let_predecessor_receiver;
  using E = env_of_t<R>;
  using Schedule = decltype(schedule(std::declval<Sch &>()));
  using Sigs = completion_signatures_of_t<Child, forwarded_environment<E>>;
  using Packets = typename transfer_packets<Sigs>::type;
  using Effects = transfer_effects<
      Sigs, completion_signatures_of_t<Schedule, forwarded_environment<E>>>;
  using Delivery = transfer_delivery<R, Packets, Effects>;
  using Predecessor = let_predecessor_receiver<transfer_operation, R, E>;

public:
  using operation_state_concept = operation_state_tag;

  template <class Receiver, class Scheduler>
  constexpr transfer_operation(
      Receiver &&receiver, Scheduler &&scheduler,
      Child
          &&source) noexcept(std::is_nothrow_constructible_v<R, Receiver> &&
                             std::is_nothrow_constructible_v<Sch, Scheduler> &&
                             noexcept(execution::connect(
                                 schedule(std::declval<Sch &>()),
                                 Delivery{nullptr, nullptr})) &&
                             noexcept(
                                 execution::connect(std::forward<Child>(source),
                                                    Predecessor{nullptr})))
      : let_receiver_storage<R>(std::forward<Receiver>(receiver)),
        delivery_(make_delivery(Sch(std::forward<Scheduler>(scheduler)),
                                Delivery{&this->value, &packet_})),
        predecessor_(execution::connect(std::forward<Child>(source),
                                        Predecessor{this})) {}

  transfer_operation(transfer_operation &&) = delete;

  constexpr const R &receiver() const noexcept { return this->value; }

  constexpr void start() & noexcept { execution::start(predecessor_); }

  template <class Channel, class... A>
  constexpr void complete(Channel tag, A &&...args) noexcept {
    using Packet = std::tuple<Channel, std::decay_t<A>...>;
    if constexpr ((std::is_nothrow_constructible_v<std::decay_t<A>, A> &&
                   ...)) {
      packet_.template emplace<Packet>(tag, std::forward<A>(args)...);
    } else {
      try {
        packet_.template emplace<Packet>(tag, std::forward<A>(args)...);
      } catch (...) {
        packet_.template emplace<std::tuple<set_error_t, std::exception_ptr>>(
            execution::set_error, std::current_exception());
      }
    }

    execution::start(delivery_);
  }

private:
  static constexpr auto
  make_delivery(Sch &&scheduler, Delivery receiver) noexcept(
      noexcept(execution::connect(schedule(scheduler), std::move(receiver)))) {
    return execution::connect(schedule(scheduler), std::move(receiver));
  }

  Packets packet_;
  connect_result_t<Schedule, Delivery> delivery_;
  connect_result_t<Child, Predecessor> predecessor_;
};

struct unavailable_sender {
  using sender_concept = sender_tag;

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return unavailable_signatures{};
  }
};

template <class Child, bool IsNothrow> struct start_child {
  Child child;

  constexpr Child operator()() && noexcept(IsNothrow) {
    return std::move(child);
  }
};

} // namespace detail

struct continues_on_t {
  template <sender S, scheduler Sch>
  constexpr auto operator()(S &&source, Sch &&scheduler) const
      noexcept(noexcept(detail::make_sender<continues_on_t>(
          std::forward<Sch>(scheduler),
          schedule_from(std::forward<S>(source))))) {
    return detail::make_sender<continues_on_t>(
        std::forward<Sch>(scheduler), schedule_from(std::forward<S>(source)));
  }

  template <scheduler Sch>
  constexpr auto operator()(Sch &&scheduler) const noexcept(noexcept(
      detail::bind_adaptor<continues_on_t>(std::forward<Sch>(scheduler)))) {
    return detail::bind_adaptor<continues_on_t>(std::forward<Sch>(scheduler));
  }

  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    return detail::transfer_attributes<
        std::remove_cvref_t<detail::expression_data_t<const Self &>>,
        std::remove_cvref_t<detail::expression_child_t<const Self &>>>{
        self.template get<0>()};
  }

  template <class Self, class... E> static consteval auto signatures() {
    using Sch = std::remove_cvref_t<detail::expression_data_t<Self>>;

    using Schedule = decltype(schedule(std::declval<Sch &>()));

#if defined(FLOW_EXECUTION_CXX26_PACKS)
    return detail::map_signature_queries(
        [](auto child, auto scheduled) {
          return detail::transfer_signatures(child, scheduled);
        },
        []<class = void>() {
          return detail::discover_signatures<
              detail::expression_child_t<Self>,
              detail::forwarded_environment<E>...>();
        },
        []<class = void>() {
          return detail::discover_signatures<
              Schedule, detail::forwarded_environment<E>...>();
        });
#else
    return detail::map_signatures(
        [](auto child, auto scheduled) {
          return detail::transfer_signatures(child, scheduled);
        },
        detail::discover_signatures<detail::expression_child_t<Self>,
                                    detail::forwarded_environment<E>...>(),
        detail::discover_signatures<Schedule,
                                    detail::forwarded_environment<E>...>());
#endif
  }

  template <class Self, class R>
  using operation = detail::transfer_operation<
      std::remove_cvref_t<R>,
      std::remove_cvref_t<detail::expression_data_t<Self>>,
      detail::expression_child_t<Self>>;

  template <class Self, receiver R>
  static constexpr auto
  connect(Self &&self, R &&receiver) noexcept(noexcept(operation<Self, R>{
      std::forward<R>(receiver), std::forward<Self>(self).template get<0>(),
      std::forward<Self>(self).template get<1>()})) {
    return operation<Self, R>{std::forward<R>(receiver),
                              std::forward<Self>(self).template get<0>(),
                              std::forward<Self>(self).template get<1>()};
  }
};

inline constexpr continues_on_t continues_on{};

namespace detail {

// The first hop may fail before the child starts. Only a value is
// unconditionally attributable to the child. Never substitute the launch
// resource for a migrating child or for an unclassified failure.
template <bool Unknown> struct launch_placement : no_completion_placement {
  template <class Sig, class Attr, class E> static consteval bool conflict() {
    return Unknown;
  }
};

template <class Self, class Sch, class Child, class Attr>
struct launch_attributes : completion_attrs<Attr, launch_placement<false>> {
  using Base = completion_attrs<Attr, launch_placement<false>>;
  using Base::query;
  Sch scheduler;

  using Hop = decltype(continues_on(just(), std::declval<Sch>()));
  using Factory =
      start_child<Child, std::is_nothrow_move_constructible_v<Self>>;
  using Lowered = sender_expression<let_value_t, Factory, Hop>;
  template <class E> using Forward = forwarded_environment<const E &>;
  template <class E> using Overlay = let_overlay<set_value_t, Hop &&, E>;
  template <class E> using Inner = env<const Overlay<E> &, Forward<E>>;

  // The dispatch domain chooses the lowering before we know the delivery
  // scheduler. Keep the existing default dispatch independent of that query.
  template <class E>
  constexpr default_domain query(get_completion_domain_t<>,
                                 const E &) const noexcept {
    return {};
  }

  // Only a group query may use this marker. It is not proof by itself.
  struct needs_group {};

  template <class Sig, class E, bool Group = false>
  static consteval auto site() {
    using Tag = typename signature_parts<Sig>::tag;
    if constexpr (uniform_route_transform<Self, E, Lowered> &&
                  route_transform<Hop, Forward<E>, Hop> &&
                  requires(const Overlay<E> &overlay) {
                    { overlay.scheduler } -> snapshot_scheduler;
                  } && sender_in<Hop, Forward<E>> &&
                  sender_in<Child, Inner<E>>) {
      using First = completion_signatures_of_t<Hop, Forward<E>>;

      using Sigs = completion_signatures_of_t<Child, Inner<E>>;

      constexpr bool launch_failure =
          !std::same_as<Tag, set_value_t> &&
          terminal_paths<unknown_site, First>::template contains_signature<Sig>;
      constexpr bool setup_failure =
          std::same_as<Sig, set_error_t(std::exception_ptr)> &&
          (!std::is_nothrow_invocable_v<Factory> ||
           throws_nested_connect<Inner<E>, Child>());
      constexpr bool child_path =
          terminal_paths<start_site, Sigs>::template contains_signature<Sig>;
      if constexpr (launch_failure) {
        // Only a disjoint rejection may use the first hop's guarantee.
        if constexpr (!child_path && !setup_failure &&
                      requires(const env_of_t<Hop> &attrs,
                               const Forward<E> &env) {
                        {
                          get_completion_scheduler<Tag>(attrs, env)
                        } noexcept -> snapshot_scheduler;
                      })
          return schedule_site<Tag>{};
        else if constexpr (!child_path && !setup_failure &&
                           requires(const env_of_t<Hop> &attrs,
                                    const Forward<E> &env) {
                             {
                               try_query(attrs, signature_scheduler_t<Sig>{},
                                         env)
                             } noexcept -> snapshot_scheduler;
                           })
          return schedule_site<signature_scheduler_t<Sig>>{};
        else
          return unknown_site{};
      } else if constexpr (!child_path) {
        return std::conditional_t<setup_failure, start_site, unknown_site>{};
      } else if constexpr (completes_inline<Child, Inner<E>>()) {
        return start_site{};
      } else if constexpr (setup_failure ||
                           !preserves_child_route<Child, Inner<E>>()) {
        return unknown_site{};
      } else if constexpr (requires(const Attr &attrs, const Inner<E> &inner) {
                             {
                               get_completion_scheduler<Tag>(attrs, inner)
                             } noexcept -> snapshot_scheduler;
                           }) {
        return get_completion_scheduler<Tag>;
      } else if constexpr (requires(const Attr &attrs, const Inner<E> &inner) {
                             {
                               try_query(attrs, signature_scheduler_t<Sig>{},
                                         inner)
                             } noexcept -> snapshot_scheduler;
                           }) {
        return signature_scheduler_t<Sig>{};
      } else if constexpr (group_conflict<std::remove_cvref_t<Attr>, Sig,
                                          Inner<E>>) {
        return unknown_site{};
      } else if constexpr (requires(const Attr &attrs, const Inner<E> &inner) {
                             {
                               attrs.shared_scheduler(shared_route<Sig>{},
                                                      inner)
                             } noexcept -> snapshot_scheduler;
                           }) {
        return shared_route<Sig>{};
      } else if constexpr (Group) {
        return needs_group{};
      } else {
        return unknown_site{};
      }
    } else {
      return unknown_site{};
    }
  }

private:
  // Both queries must reconstruct exactly the environment of the child.
  template <class Sig, class Key, class E>
  constexpr auto read(const E &e) const noexcept {
    using Tag = typename signature_parts<Sig>::tag;

    const env_of_t<Hop> hop{scheduler};
    const Forward<E> forwarded{e};
    if constexpr (std::same_as<Key, schedule_site<Tag>>)
      return detail::read_completion_scheduler<Tag, true>(hop, forwarded);
    else if constexpr (std::same_as<Key,
                                    schedule_site<signature_scheduler_t<Sig>>>)
      return try_query(hop, signature_scheduler_t<Sig>{}, forwarded);
    else {
      const Overlay<E> overlay{
          detail::read_completion_scheduler<set_value_t, true>(hop, forwarded)};

      const Inner<E> inner{overlay, forwarded};
      if constexpr (std::same_as<Key, start_site>)
        return overlay.scheduler;
      else if constexpr (std::same_as<Key, signature_scheduler_t<Sig>>)
        return try_query(this->environment, Key{}, inner);
      else if constexpr (std::same_as<Key, get_completion_scheduler_t<Tag>>)
        return detail::read_completion_scheduler<Tag, true>(this->environment,
                                                            inner);
      else
        return std::as_const(this->environment).shared_scheduler(Key{}, inner);
    }
  }

  // An exact key proves only one route. Equal scheduler types do not
  // establish a common resource for different keys.
  template <class Sig, class E> using Site = decltype(site<Sig, E>());

  template <class Sig>
  using Channel =
      get_completion_scheduler_t<typename signature_parts<Sig>::tag>;

  template <class Sig, class E>
  static constexpr bool child_site =
      !group_conflict<std::remove_cvref_t<Attr>, Sig, Inner<E>> &&
      (std::same_as<Site<Sig, E>, Channel<Sig>> ||
       std::same_as<Site<Sig, E>, signature_scheduler_t<Sig>> ||
       std::same_as<Site<Sig, E>, shared_route<Sig>> ||
       std::same_as<decltype(site<Sig, E, true>()), needs_group>);

  template <class E, class First, class... Rest>
  static consteval auto shared_site() {
    using Key = Site<First, E>;

    using Group = shared_route<First, Rest...>;
    if constexpr (sizeof...(Rest) == 0) {
      return Key{};
    } else if constexpr ((std::same_as<Key, start_site> ||
                          std::same_as<Key, Channel<First>>) &&
                         (std::same_as<Key, Site<Rest, E>> && ...)) {
      return Key{};
    } else if constexpr (child_site<First, E> && (child_site<Rest, E> && ...) &&
                         requires(const Attr &attrs, const Inner<E> &inner) {
                           {
                             std::as_const(attrs).shared_scheduler(Group{},
                                                                   inner)
                           } noexcept -> snapshot_scheduler;
                         }) {
      return Group{};
    } else {
      return unknown_site{};
    }
  }

  template <class Tag, class E> static consteval auto channel() {
    if constexpr (uniform_completion_signatures<Self, E>())
      return channel_keys<Tag, completion_signatures_of_t<Self, E>>{};
    else
      return types<>{};
  }

  template <class E, class First, class... Rest>
    requires(
        !std::same_as<decltype(shared_site<E, First, Rest...>()), unknown_site>)
  constexpr auto read_channel(types<First, Rest...>,
                              const E &e) const noexcept {
    using Key = decltype(shared_site<E, First, Rest...>());
    return read<First, Key>(e);
  }

public:
  template <class Tag, class E>
    requires requires(const launch_attributes &attrs, const E &e) {
      attrs.read_channel(channel<Tag, E>(), e);
    }
  constexpr auto query(get_completion_scheduler_t<Tag>,
                       const E &e) const noexcept {
    return read_channel(channel<Tag, E>(), e);
  }

  template <class Sig, class E>
    requires(!std::same_as<Site<Sig, E>, unknown_site>)
  constexpr auto query(signature_scheduler_t<Sig>, const E &e) const noexcept {
    return read<Sig, Site<Sig, E>>(e);
  }

  template <class First, class... Rest, class E>
    requires(
        !std::same_as<decltype(shared_site<E, First, Rest...>()), unknown_site>)
  constexpr auto shared_scheduler(shared_route<First, Rest...>,
                                  const E &e) const noexcept {
    using Key = decltype(shared_site<E, First, Rest...>());
    return read<First, Key>(e);
  }

  template <class Sig, class E>
    requires std::same_as<decltype(site<Sig, E>()), unknown_site>
  constexpr std::true_type query(route_conflict<Sig>,
                                 const E &) const noexcept {
    return {};
  }
};

// A missing singleton must still hide the parent scheduler in let_*.
// A complete group may be requested unless the site itself is ambiguous.
template <class S, class Sch, class Child, class Attr, class Sig, class E>
inline constexpr bool group_conflict<launch_attributes<S, Sch, Child, Attr>,
                                     Sig, E> =
    std::same_as<decltype(launch_attributes<S, Sch, Child, Attr>::template site<
                          Sig, E, true>()),
                 unknown_site>;

// This is the one type-changing child transform understood by packing.
template <class S, class Sch, class Child, class Attr>
struct route_lowering<S, launch_attributes<S, Sch, Child, Attr>> {
  using type = typename launch_attributes<S, Sch, Child, Attr>::Lowered;
};

} // namespace detail

struct starts_on_t {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    using Sch = std::remove_cvref_t<detail::expression_data_t<const Self &>>;

    using Child = std::remove_cvref_t<detail::expression_child_t<const Self &>>;
    if constexpr (detail::snapshot_scheduler<Sch>) {
      using Attr = decltype(get_env(self.template get<1>()));

      return detail::launch_attributes<Self, Sch, Child, Attr>{
          {{get_env(self.template get<1>())}}, self.template get<0>()};
    } else {
      return detail::child_completion_attrs<detail::launch_placement<true>>(
          self);
    }
  }

  template <scheduler Sch, sender S>
  constexpr auto operator()(Sch &&scheduler, S &&source) const
      noexcept(noexcept(detail::make_sender<starts_on_t>(
          std::forward<Sch>(scheduler), std::forward<S>(source)))) {
    return detail::make_sender<starts_on_t>(std::forward<Sch>(scheduler),
                                            std::forward<S>(source));
  }

  template <class S>
  using factory = detail::start_child<
      std::decay_t<detail::expression_child_t<S>>,
      std::is_nothrow_move_constructible_v<std::decay_t<S>>>;

  template <class S, class E>
    requires std::same_as<tag_of_t<S>, starts_on_t>
  static constexpr auto
  transform_sender(set_value_t, S &&source, const E &) noexcept(noexcept(
      let_value(continues_on(just(),
                             std::declval<detail::expression_data_t<S>>()),
                factory<S>{std::declval<detail::expression_child_t<S>>()}))) {
    return let_value(
        continues_on(just(), std::forward<S>(source).template get<0>()),
        factory<S>{std::forward<S>(source).template get<1>()});
  }
};

template <class Sch, class Child>
inline constexpr bool detail::known_route_lowering<
    set_value_t, detail::sender_expression<starts_on_t, Sch, Child>> = true;

inline constexpr starts_on_t starts_on{};

struct on_t {
  template <class Self>
  static constexpr auto get_attrs(const Self &self) noexcept {
    return detail::child_completion_attrs<detail::no_completion_placement>(
        self);
  }

private:
  template <class S, class E>
  using origin_scheduler =
      std::decay_t<decltype(get_completion_scheduler<set_value_t>(
          get_env(std::declval<detail::expression_child_t<S> &>()),
          std::declval<const E &>()))>;

  template <class S, class E>
  static constexpr auto
  restore_start(S &&source, const E &environment) noexcept(noexcept(
      continues_on(starts_on(std::forward<S>(source).template get<0>(),
                             std::forward<S>(source).template get<1>()),
                   auto(get_start_scheduler(environment)))))
      -> decltype(continues_on(
          starts_on(std::forward<S>(source).template get<0>(),
                    std::forward<S>(source).template get<1>()),
          auto(get_start_scheduler(environment)))) {
    auto origin = get_start_scheduler(environment);

    return continues_on(starts_on(std::forward<S>(source).template get<0>(),
                                  std::forward<S>(source).template get<1>()),
                        std::move(origin));
  }

  template <class S, class E>
  static constexpr auto
  restore_completion(S &&source, const E &environment) noexcept(
      noexcept(auto(get_completion_scheduler<set_value_t>(
          get_env(source.template get<1>()), environment))) &&
      noexcept(continues_on(
          std::get<1>(std::forward<S>(source).template get<0>())(
              continues_on(std::forward<S>(source).template get<1>(),
                           std::get<0>(source.template get<0>()))),
          std::declval<origin_scheduler<S, E> &>())))
      -> decltype(continues_on(
          std::get<1>(std::forward<S>(source).template get<0>())(
              continues_on(std::forward<S>(source).template get<1>(),
                           std::get<0>(source.template get<0>()))),
          std::declval<origin_scheduler<S, E> &>())) {
    auto origin = get_completion_scheduler<set_value_t>(
        get_env(source.template get<1>()), environment);

    return continues_on(
        std::get<1>(std::forward<S>(source).template get<0>())(
            continues_on(std::forward<S>(source).template get<1>(),
                         std::get<0>(source.template get<0>()))),
        origin);
  }

  template <class S, class E> static consteval bool rewrite_is_nothrow() {
    if constexpr (scheduler<detail::expression_data_t<S>>) {
      if constexpr (requires {
                      restore_start(std::declval<S>(),
                                    std::declval<const E &>());
                    }) {
        return noexcept(
            restore_start(std::declval<S>(), std::declval<const E &>()));
      }
    } else {
      if constexpr (requires {
                      restore_completion(std::declval<S>(),
                                         std::declval<const E &>());
                    }) {
        return noexcept(
            restore_completion(std::declval<S>(), std::declval<const E &>()));
      }
    }

    return true;
  }

public:
  template <scheduler Sch, sender S>
  constexpr auto operator()(Sch &&scheduler, S &&source) const
      noexcept(noexcept(detail::make_sender<on_t>(std::forward<Sch>(scheduler),
                                                  std::forward<S>(source)))) {
    return detail::make_sender<on_t>(std::forward<Sch>(scheduler),
                                     std::forward<S>(source));
  }

  template <scheduler Sch, detail::adaptor_closure C>
    requires detail::movable_value<C>
  constexpr auto operator()(Sch &&scheduler, C &&closure) const
      noexcept(noexcept(detail::bind_adaptor<on_t>(std::forward<Sch>(scheduler),
                                                   std::forward<C>(closure)))) {
    return detail::bind_adaptor<on_t>(std::forward<Sch>(scheduler),
                                      std::forward<C>(closure));
  }

  template <sender S, scheduler Sch, detail::adaptor_closure C>
    requires detail::movable_value<C>
  constexpr auto operator()(S &&source, Sch &&scheduler, C &&closure) const
      noexcept(noexcept(detail::make_sender<on_t>(
          std::tuple<std::decay_t<Sch>, std::decay_t<C>>(
              std::forward<Sch>(scheduler), std::forward<C>(closure)),
          std::forward<S>(source)))) {
    return detail::make_sender<on_t>(
        std::tuple<std::decay_t<Sch>, std::decay_t<C>>(
            std::forward<Sch>(scheduler), std::forward<C>(closure)),
        std::forward<S>(source));
  }

  template <class S, class E>
    requires std::same_as<tag_of_t<S>, on_t>
  static constexpr auto
  transform_sender(set_value_t, S &&source,
                   const E &environment) noexcept(rewrite_is_nothrow<S, E>()) {
    if constexpr (scheduler<detail::expression_data_t<S>>) {
      if constexpr (requires {
                      restore_start(std::forward<S>(source), environment);
                    }) {
        return restore_start(std::forward<S>(source), environment);
      } else {
        return detail::unavailable_sender{};
      }
    } else {
      if constexpr (requires {
                      restore_completion(std::forward<S>(source), environment);
                    }) {
        return restore_completion(std::forward<S>(source), environment);
      } else {
        return detail::unavailable_sender{};
      }
    }
  }
};

inline constexpr on_t on{};

} // namespace flow::execution
