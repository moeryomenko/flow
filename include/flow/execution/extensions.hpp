#pragma once

#include <flow/detail/execution/bounded-consume.hpp>
#include <flow/detail/execution/semaphore.hpp>
#include <flow/detail/execution/sequence-algorithms.hpp>
#include <flow/detail/execution/sequence-composition.hpp>
#include <flow/detail/execution/sequence-erasure.hpp>
#include <flow/detail/execution/sequence-flatten.hpp>
#include <flow/detail/execution/sequence.hpp>
#include <flow/execution.hpp>
#include <flow/ext/cleanup.hpp>
#include <flow/ext/erased.hpp>
#include <flow/ext/handoff.hpp>
#include <flow/ext/queue.hpp>
#include <flow/ext/time.hpp>
#include <flow/static-connect.hpp>

#include <concepts>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

namespace flow::execution {

using ::flow::bounded_queue;
using ::flow::queue_delivery_cause;
using ::flow::queue_delivery_error;
using ::flow::queue_limits;
using ::flow::queue_resource_error;
using ::flow::queue_status;
using ::flow::queue_storage_error;
using ::flow::ext::indexed_result;
using ::flow::ext::timeout_error;

namespace detail {

template <class Start> struct cleanup_start {
  [[no_unique_address]] Start start;
  const Start &query(child_start_query) const noexcept { return start; }
};

// A cleanup can follow any primary completion. Use only a single proven
// primary channel. A resource use always follows acquire value.
template <class Input, class Env, bool Resource> struct cleanup_context {
  using E = child_environment<Env>;

  static consteval auto origin() {
    if constexpr (uniform_completion_signatures<Input, E>() &&
                  preserves_child_route<Input, E>()) {
      using Sigs = completion_signatures_of_t<Input, E>;

      constexpr bool v = count_signatures<set_value_t, Sigs> != 0;
      constexpr bool e = count_signatures<set_error_t, Sigs> != 0;
      constexpr bool s = count_signatures<set_stopped_t, Sigs> != 0;
      if constexpr (v && (Resource || (!e && !s)))
        return set_value_t{};
      else if constexpr (e && !v && !s)
        return set_error_t{};
      else if constexpr (s && !v && !e)
        return set_stopped_t{};
      else
        return unknown_site{};
    } else {
      return unknown_site{};
    }
  }

  static auto snapshot(const Input &source, const Env &env) noexcept {
    using Tag = decltype(origin());
    if constexpr (completion_tag<Tag> && requires(const E &e) {
                    {
                      get_completion_scheduler<Tag>(get_env(source), e)
                    } noexcept -> snapshot_scheduler;
                  }) {
      return start_environment{
          read_completion_scheduler<Tag, true>(get_env(source), E{env})};
    } else if constexpr (preserves_child_route<Input, E>() &&
                         completes_inline<Input, E>() && requires(const E &e) {
                           {
                             get_start_scheduler(e)
                           } noexcept -> snapshot_scheduler;
                         }) {
      return start_environment{get_start_scheduler(E{env})};
    } else {
      return unknown_site{};
    }
  }

  using Start = decltype(snapshot(std::declval<const Input &>(),
                                  std::declval<const Env &>()));
  using Next = native::detail::joined_env<cleanup_start<Start>, Env>;
  // The last retirement, a use setup failure or the start frame can run
  // release. Neither the acquire nor the use site proves where this is.
  using Release = native::detail::joined_env<cleanup_start<unknown_site>, Env>;
  [[no_unique_address]] Start start;

  explicit cleanup_context(const native_child<Input> &input,
                           const Env &env) noexcept
      : start(snapshot(input.source, env)) {}
  Next next(Env env) const noexcept { return {{start}, env}; }
  static Release release(Env env) noexcept { return {{}, env}; }
};

} // namespace detail
} // namespace flow::execution

namespace flow::ext::detail {
template <class Input, class Env, bool Resource>
struct cleanup_context<execution::detail::native_child<Input>, Env, Resource>
    : execution::detail::cleanup_context<Input, Env, Resource> {
  using execution::detail::cleanup_context<Input, Env,
                                           Resource>::cleanup_context;
};
} // namespace flow::ext::detail

namespace flow::execution {
namespace detail {

template <class E> struct cleanup_probe {
  const E &env;
  const E &get_env() const noexcept { return env; }
};

template <class Tag, class Data, class Input, class... Rest>
  requires(std::same_as<Tag, ext::finally_t> ||
           std::same_as<Tag, ext::finally_always_t> ||
           std::same_as<Tag, ext::with_resource_t>)
struct extension_attrs<native::detail::sender_expression<
    Tag, Data, native_child<Input>, Rest...>> {
  using Source =
      native::detail::sender_expression<Tag, Data, native_child<Input>,
                                        Rest...>;
  static constexpr bool resource = std::same_as<Tag, ext::with_resource_t>;
  const Source &source;

  template <class E> using Bridge = native_poll_environment<cleanup_probe<E>>;
  template <class E>
  using Env = native::detail::scoped_forwarding_env<Bridge<E>>;

  // Keep the extension's existing dispatch domain independent of the
  // public channel calculation below.
  auto query(get_completion_domain_t<>, const auto &) const noexcept {
    return default_domain{};
  }

  template <class Channel, class E>
  static auto resolve(const Source &s, const Env<E> &env) noexcept {
    using First = child_environment<Env<E>>;

    const auto &input = s.template get<2>();
    if constexpr (!native::sender_in<Source, Bridge<E>> ||
                  !uniform_route_transform<extension_sender<Source>, E,
                                           extension_sender<Source>> ||
                  !uniform_completion_signatures<Input, First>() ||
                  !preserves_child_route<Input, First>()) {
      return unknown_site{};
    } else {
      using Primary = completion_signatures_of_t<Input, First>;

      constexpr bool primary = count_signatures<Channel, Primary> != 0;
      if constexpr (resource) {
        using Plan = ext::detail::resource_plan_t<Source, Bridge<E>>;

        using Use =
            decltype(public_signatures(typename Plan::Outcomes::signatures{}));

        using Released =
            decltype(public_signatures(typename Plan::ReleaseFailures{}));
        // A release sender does not exist until acquire succeeds. Do not
        // invoke its factory or infer an instance from its type.
        if constexpr (!std::same_as<Channel, set_value_t> && primary &&
                      count_signatures<Channel, Use> == 0 &&
                      count_signatures<Channel, Released> == 0 &&
                      (!std::same_as<Channel, set_error_t> || Plan::nothrow))
          return read<Channel>(input.source, First{env});
        else
          return unknown_site{};
      } else {
        using Plan = ext::detail::finally_plan_t<Source, Bridge<E>>;

        using Context = cleanup_context<Input, Env<E>, false>;

        using Next = child_environment<typename Context::Next>;

        const auto &cleanup = s.template get<3>().source;

        using Cleanup = std::remove_cvref_t<decltype(cleanup)>;
        if constexpr (!uniform_completion_signatures<Cleanup, Next>() ||
                      !preserves_child_route<Cleanup, Next>()) {
          return unknown_site{};
        } else {
          using Last = completion_signatures_of_t<Cleanup, Next>;

          constexpr bool error = std::same_as<Channel, set_error_t>;
          constexpr bool capture = error && !Plan::Outcomes::nothrow;
          constexpr bool bypass = capture && std::same_as<Tag, ext::finally_t>;
          constexpr bool replay = count_signatures<set_value_t, Last> != 0 &&
                                  (primary || (capture && !bypass));
          constexpr bool override_result =
              !std::same_as<Channel, set_value_t> &&
              count_signatures<Channel, Last> != 0;
          // A failed capture may bypass cleanup. A guaranteed inline
          // cleanup also delivers directly on the primary completion site.
          constexpr bool direct = bypass && !replay && !override_result;

          constexpr bool local =
              (replay || override_result) && completes_inline<Cleanup, Next>();
          if constexpr ((direct || local) && requires {
                          Context::snapshot(input.source, env).scheduler;
                        }) {
            return Context::snapshot(input.source, env).scheduler;
          } else if constexpr (!bypass && replay != override_result) {
            using Route = std::conditional_t<replay, set_value_t, Channel>;
            return read<Route>(cleanup, Next{Context(input, env).next(env)});
          } else {
            return unknown_site{};
          }
        }
      }
    }
  }

  template <class Channel, class S, class E>
  static auto read(const S &s, const E &e) noexcept {
    if constexpr (requires {
                    {
                      get_completion_scheduler<Channel>(get_env(s), e)
                    } noexcept -> snapshot_scheduler;
                  })
      return read_completion_scheduler<Channel, true>(get_env(s), e);
    else if constexpr (completes_inline<S, E>() && requires {
                         {
                           get_start_scheduler(e)
                         } noexcept -> snapshot_scheduler;
                       })
      return get_start_scheduler(e);
    else
      return unknown_site{};
  }

  template <class Channel, class E>
    requires requires(const Source &s, const Env<E> &env) {
      { resolve<Channel, E>(s, env) } -> snapshot_scheduler;
    }
  auto query(get_completion_scheduler_t<Channel>, const E &e) const noexcept {
    const cleanup_probe<E> probe{e};
    return resolve<Channel, E>(source, Env<E>{Bridge<E>{&probe}});
  }

  template <class Sig, class E>
    requires(!requires(const extension_attrs &attrs, const E &e) {
      attrs.query(get_completion_scheduler<typename signature_parts<Sig>::tag>,
                  e);
    })
  std::true_type query(route_conflict<Sig>, const E &) const noexcept {
    return {};
  }
};

template <sender S>
auto capture_child(S &&source) noexcept(
    std::is_nothrow_constructible_v<std::decay_t<S>, S>) {
  return native_child<std::decay_t<S>>{std::forward<S>(source), {}};
}

template <class F> struct child_factory {
  F factory;
  template <class... A>
    requires sender<std::invoke_result_t<F &, A...>>
  auto operator()(A &&...args) noexcept(
      noexcept(capture_child(std::invoke(factory, std::forward<A>(args)...)))) {
    return capture_child(std::invoke(factory, std::forward<A>(args)...));
  }
};

template <auto &Adaptor> struct extension_adaptor {
  template <sender... S>
    requires requires(S &&...sources) {
      Adaptor(capture_child(std::forward<S>(sources))...);
    }
  auto operator()(S &&...sources) const {
    return extension_sender{
        Adaptor(capture_child(std::forward<S>(sources))...)};
  }
};

} // namespace detail

inline constexpr detail::extension_adaptor<::flow::ext::finally> finally{};
inline constexpr detail::extension_adaptor<::flow::ext::finally_always>
    finally_always{};
inline constexpr detail::extension_adaptor<::flow::ext::when_any> when_any{};
inline constexpr detail::extension_adaptor<detail::native::split> split{};

template <sender S, class Use, class Release>
auto with_resource(S &&source, Use use, Release release) {
  return detail::extension_sender{
      ::flow::ext::with_resource(detail::capture_child(std::forward<S>(source)),
                                 detail::child_factory{std::move(use)},
                                 detail::child_factory{std::move(release)})};
}

template <class F> auto repeat_n(F factory, std::size_t count) {
  return detail::extension_sender{
      ::flow::ext::repeat_n(detail::child_factory{std::move(factory)}, count)};
}

template <sender S, scheduler Sch>
auto deliver_on_preserving(S &&source, Sch scheduler) {
  auto handoff = ::flow::ext::deliver_on_preserving(
      detail::capture_child(std::forward<S>(source)),
      detail::delivery_scheduler{std::move(scheduler)});

  return detail::extension_sender<decltype(handoff), true>{std::move(handoff)};
}

template <scheduler Sch, class D>
  requires requires(const Sch &s, D d) {
    { s.schedule_after(d) } -> sender;
  }
auto schedule_after(const Sch &scheduler, D delay) noexcept(
    noexcept(scheduler.schedule_after(delay))) {
  return scheduler.schedule_after(delay);
}

template <scheduler Sch, class D>
  requires requires(const Sch &s, D d) {
    { s.schedule_at(d) } -> sender;
  }
auto schedule_at(const Sch &scheduler, D deadline) noexcept(
    noexcept(scheduler.schedule_at(deadline))) {
  return scheduler.schedule_at(deadline);
}

template <sender S, scheduler Sch, class D>
  requires requires(const Sch &s, D d) { schedule_after(s, d); }
auto timeout_after(S &&source, Sch scheduler, D delay) {
  return detail::extension_sender{::flow::ext::timeout_after(
      detail::capture_child(std::forward<S>(source)),
      detail::delivery_scheduler{std::move(scheduler)}, delay)};
}

using detail::native::static_operation_storage;
using detail::native::static_storage_error;
using detail::native::static_storage_requirements;
using ::flow::ext::erased_queries;
using ::flow::ext::erased_storage_error;
using ::flow::ext::erased_storage_requirements;

namespace detail {

template <class R> struct owned_destination {
  using receiver_concept = native::receiver_t;
  R destination;

  auto get_env() const noexcept {
    return native_poll_environment<R>{&destination};
  }

  template <class... A>
    requires std::invocable<set_value_t, R, A...>
  void set_value(A &&...args) && noexcept {
    execution::set_value(std::move(destination), std::forward<A>(args)...);
  }
  template <class T>
    requires std::invocable<set_error_t, R, T>
  void set_error(T &&error) && noexcept {
    execution::set_error(std::move(destination), std::forward<T>(error));
  }
  void set_stopped() && noexcept
    requires std::invocable<set_stopped_t, R>
  {
    execution::set_stopped(std::move(destination));
  }
};

template <class Operation> struct prepared_operation {
  using operation_state_concept = operation_state_tag;

private:
  Operation state;

public:
  explicit prepared_operation(Operation &&op) noexcept : state(std::move(op)) {}
  void start() & noexcept { native::start(state); }
  void reset() noexcept
    requires requires { state.reset(); }
  {
    state.reset();
  }
};

template <class S> inline constexpr bool is_handoff = false;
template <class S>
inline constexpr bool is_handoff<extension_sender<S, true>> = true;

// Keep the exact discovery environment for both children. Only this root
// sees the reservation. Public children retain their own storage contracts.
template <class S, class R>
struct static_handoff_root : native::detail::static_anchor,
                             handoff_destination<std::decay_t<R>> {
  using Destination = handoff_destination<std::decay_t<R>>;
  using Child = decltype((std::declval<S>().source));
  using Control =
      ::flow::ext::handoff_detail::control<Child, typename Destination::Proxy,
                                           true>;
  static constexpr auto layout() noexcept {
    return native::detail::add_storage(
        native::detail::own_storage<static_handoff_root>(),
        Control::packet_storage);
  }
  Control operation;

  static_handoff_root(
      native::detail::static_reservation &storage, S &&sender,
      R &&receiver) noexcept(std::is_nothrow_constructible_v<Destination, R> &&
                             std::is_nothrow_constructible_v<
                                 Control, native::detail::static_anchor &,
                                 Child, typename Destination::Proxy,
                                 native::detail::static_reservation *>)
      : Destination(std::forward<R>(receiver)),
        operation(*this, std::forward<S>(sender).source, this->proxy(),
                  &storage) {}
};

template <class S, class R>
concept static_handoff_pair =
    is_handoff<std::remove_cvref_t<S>> &&
    sender_in<S, env_of_t<std::decay_t<R>>> &&
    receiver_of<R, completion_signatures_of_t<S, env_of_t<std::decay_t<R>>>> &&
    std::is_nothrow_constructible_v<static_handoff_root<S, R>,
                                    native::detail::static_reservation &, S, R>;

template <class S, class R>
concept static_pair =
    sender<S> && receiver<R> &&
    std::is_nothrow_constructible_v<std::decay_t<R>, R> &&
    (static_handoff_pair<S, R> ||
     (!is_handoff<std::remove_cvref_t<S>> &&
      native::detail::static_preparable<native_child<S &&>,
                                        owned_destination<std::decay_t<R>>>));

} // namespace detail

using static_operation =
    detail::prepared_operation<detail::native::static_operation>;
using erased_operation =
    detail::prepared_operation<::flow::ext::erased_operation>;

template <class S, class R>
  requires detail::static_pair<S, R>
[[nodiscard]] constexpr auto static_connection_requirements() noexcept {
  if constexpr (detail::static_handoff_pair<S, R>) {
    constexpr auto layout = detail::static_handoff_root<S, R>::layout();

    using Result =
        std::expected<static_storage_requirements, static_storage_error>;
    if constexpr (layout.alignment == 0)
      return Result(std::unexpected(static_storage_error::size_overflow));

    return Result(layout);
  } else
    return detail::native::static_connection_requirements<
        detail::native_child<S &&>,
        detail::owned_destination<std::decay_t<R>>>();
}

template <class S, class R>
  requires detail::static_pair<S, R>
[[nodiscard]] auto
try_prepare_static_connection(static_operation_storage &storage, S &&source,
                              R &&destination) noexcept
    -> std::expected<static_operation, static_storage_error> {
  if constexpr (detail::static_handoff_pair<S, R>) {
    return detail::native::detail::static_preparation::bind_root<
               detail::static_handoff_root<S, R>>(
               storage, std::forward<S>(source), std::forward<R>(destination))
        .transform(
            [](auto &&op) noexcept { return static_operation{std::move(op)}; });
  } else {
    using Source = detail::native_child<S &&>;

    using Target = detail::owned_destination<std::decay_t<R>>;

    return detail::native::detail::static_preparation::bind_as<Source, Target>(
               storage, source, destination,
               [&]() noexcept { return Source{std::forward<S>(source), {}}; },
               [&]() noexcept { return Target{std::forward<R>(destination)}; })
        .transform(
            [](auto &&op) noexcept { return static_operation{std::move(op)}; });
  }
}

template <class Signatures, class Queries = erased_queries<>> class any_sender {
  using Model =
      ::flow::ext::any_sender<decltype(detail::native_signatures(Signatures{})),
                              Queries>;
  Model model_;

public:
  using sender_concept = sender_tag;
  static constexpr auto inline_capacity = Model::inline_capacity;
  static constexpr auto inline_alignment = Model::inline_alignment;

  template <class S>
    requires(!std::same_as<std::remove_cvref_t<S>, any_sender>) &&
            requires(S &&source) {
              {
                Model(detail::capture_child(std::forward<S>(source)))
              } noexcept;
            }
  explicit any_sender(S &&source) noexcept
      : model_(detail::capture_child(std::forward<S>(source))) {}

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return Signatures{};
  }

  template <receiver R>
    requires detail::receiver_of<R, Signatures> && requires(
                                                       const Model &model) {
      model.template requirements<detail::owned_destination<std::decay_t<R>>>();
    }
  [[nodiscard]] auto requirements() const noexcept {
    return model_
        .template requirements<detail::owned_destination<std::decay_t<R>>>();
  }

  template <receiver R>
    requires detail::receiver_of<R, Signatures> &&
             std::is_nothrow_constructible_v<std::decay_t<R>, R> &&
             requires(const any_sender &source) {
               source.template requirements<R>();
             }
  [[nodiscard]] auto connect_checked(std::span<std::byte> backing,
                                     R &&destination) & noexcept
      -> std::expected<erased_operation, erased_storage_error> {
    using Target = detail::owned_destination<std::decay_t<R>>;

    return model_
        .template connect_checked_as<Target>(
            backing,
            [&]() noexcept { return Target{std::forward<R>(destination)}; })
        .transform(
            [](auto &&op) noexcept { return erased_operation{std::move(op)}; });
  }

  template <receiver R>
    requires detail::receiver_of<R, Signatures> &&
             requires(Model &&model,
                      detail::owned_destination<std::decay_t<R>> &&target) {
               std::move(model).connect(std::move(target));
             }
  auto connect(R &&destination) && {
    return erased_operation{
        std::move(model_).connect(detail::owned_destination<std::decay_t<R>>{
            std::forward<R>(destination)})};
  }
};

template <class Signatures, class Queries = erased_queries<>>
class any_receiver;

template <class... Sigs, class Queries>
class any_receiver<completion_signatures<Sigs...>, Queries> {
  template <class Sig>
  using entry = ::flow::ext::erased_detail::completion_entry<Sig>;
  using Environment = ::flow::ext::erased_detail::environment<Queries>;
  void *target_;
  Environment environment_;
  std::tuple<entry<typename entry<Sigs>::dispatch_signature>...> channels_;

  template <class Tag, class... A> void complete(A &&...args) noexcept {
    std::get<entry<Tag(A && ...)>>(channels_).invoke(target_,
                                                     std::forward<A>(args)...);
  }

public:
  using receiver_concept = receiver_tag;

  template <class R>
    requires(!std::same_as<R, any_receiver>) &&
                detail::receiver_of<R, completion_signatures<Sigs...>> &&
                Environment::template
  supported<R> explicit any_receiver(R &receiver) noexcept
      : target_(std::addressof(receiver)), environment_(receiver),
        channels_(entry<typename entry<Sigs>::dispatch_signature>(
            std::in_place_type<R>)...) {}

  auto get_env() const noexcept { return environment_; }

  template <class... A>
    requires ::flow::ext::erased_detail::declares_dispatch<set_value_t(A &&...),
                                                           Sigs...>
  void set_value(A &&...args) && noexcept {
    complete<set_value_t>(std::forward<A>(args)...);
  }

  template <class T>
    requires ::flow::ext::erased_detail::declares_dispatch<set_error_t(T &&),
                                                           Sigs...>
  void set_error(T &&error) && noexcept {
    complete<set_error_t>(std::forward<T>(error));
  }

  void set_stopped() && noexcept
    requires ::flow::ext::erased_detail::declares_dispatch<set_stopped_t(),
                                                           Sigs...>
  {
    complete<set_stopped_t>();
  }
};

// A borrowed, copyable scheduler view. The resource must outlive the view.
template <class Signatures = completion_signatures<set_value_t()>,
          class Queries = erased_queries<>>
class any_scheduler {
  using Source = any_sender<Signatures, Queries>;
  struct table {
    Source (*schedule)(const void *) noexcept;
    forward_progress_guarantee (*progress)(const void *) noexcept;
    bool (*equal)(const void *, const void *) noexcept;
  };

  template <class S>
  static constexpr table operations{
      [](const void *p) noexcept {
        return Source(execution::schedule(*static_cast<const S *>(p)));
      },
      [](const void *p) noexcept {
        return get_forward_progress_guarantee(*static_cast<const S *>(p));
      },
      [](const void *a, const void *b) noexcept {
        return *static_cast<const S *>(a) == *static_cast<const S *>(b);
      }};
  const void *target_;
  const table *table_;

public:
  using scheduler_concept = scheduler_tag;
  template <class S>
    requires(!std::same_as<std::remove_cv_t<S>, any_scheduler>) &&
                scheduler<const S &> && requires(const S &s) {
                  { Source(execution::schedule(s)) } noexcept;
                  { bool(s == s) } noexcept;
                }
  explicit any_scheduler(S &s) noexcept
      : target_(std::addressof(s)), table_(&operations<std::remove_cv_t<S>>) {}

  auto schedule() const noexcept { return table_->schedule(target_); }
  auto query(get_forward_progress_guarantee_t) const noexcept {
    return table_->progress(target_);
  }
  bool operator==(const any_scheduler &other) const noexcept {
    return table_ == other.table_ && table_->equal(target_, other.target_);
  }
};

template <class Signatures, class Queries, class Tag>
inline constexpr bool detail::permits_completion_fallback<
    any_scheduler<Signatures, Queries>, Tag> = false;

template <class S>
  requires sender<S> &&
           detail::native::detail::splittable<detail::native_child<S &&>, true>
[[nodiscard]] constexpr auto static_split_requirements() noexcept {
  return detail::native::static_split_requirements<
      detail::native_child<S &&>>();
}

template <sender S>
  requires requires { static_split_requirements<S>(); }
[[nodiscard]] auto try_prepare_static_split(static_operation_storage &storage,
                                            S &&source) noexcept {
  return detail::native::detail::static_split_preparation::bind_as<
             detail::native_child<S &&>>(storage, source,
                                         [&]() noexcept {
                                           return detail::native_child<S &&>{
                                               std::forward<S>(source), {}};
                                         })
      .transform([](auto &&shared) noexcept {
        return detail::extension_sender{std::move(shared)};
      });
}

} // namespace flow::execution
