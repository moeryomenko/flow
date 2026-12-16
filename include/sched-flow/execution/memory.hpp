#pragma once

#include <sched-flow/execution.hpp>
#include <sched-flow/memory/resource.hpp>

#include <concepts>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

namespace flow::execution {

struct get_memory_resource_t : forwarding_query_t {
  template <class Env>
    requires requires(const Env &environment, get_memory_resource_t query) {
      { environment.query(query) } noexcept;
      requires std::is_nothrow_constructible_v<
          std::shared_ptr<::sched_flow::memory::memory_resource>,
          decltype(environment.query(query))>;
    }
  auto operator()(const Env &environment) const noexcept
      -> std::shared_ptr<::sched_flow::memory::memory_resource> {
    return environment.query(*this);
  }
};

inline constexpr get_memory_resource_t get_memory_resource{};

namespace detail {

struct memory_resource_environment {
  std::shared_ptr<::sched_flow::memory::memory_resource> resource;

  auto query(get_memory_resource_t) const noexcept { return resource; }

  auto query(get_allocator_t) const noexcept {
    return ::sched_flow::memory::retained_allocator<std::byte>{resource};
  }
};

template <class Attributes>
struct resource_schedule_attributes : memory_resource_environment {
  Attributes source;

  using memory_resource_environment::query;

  template <class Query, class Fn, class... E>
  constexpr decltype(auto)
  with_projected_completion_environments(const Query &query, Fn &&fn,
                                         E &&...environments) const noexcept {
    return with_completion_environments(source, query, std::forward<Fn>(fn),
                                        std::forward<E>(environments)...);
  }

  template <class Q, class... A>
    requires(!std::same_as<Q, get_memory_resource_t> &&
             !std::same_as<Q, get_allocator_t> &&
             has_query<Attributes, Q, A...>)
  decltype(auto) query(const Q &query, A &&...args) const noexcept(
      noexcept(std::as_const(source).query(query, std::forward<A>(args)...))) {
    return std::as_const(source).query(query, std::forward<A>(args)...);
  }
};

template <class Attributes, class Q>
inline constexpr bool permits_query_without_arguments<
    resource_schedule_attributes<Attributes>, Q> =
    permits_query_without_arguments<std::remove_cvref_t<Attributes>, Q>;

template <class Attributes>
inline constexpr bool
    projects_completion_environment<resource_schedule_attributes<Attributes>> =
        true;

template <sender S> class resource_schedule_sender {
  template <class Self>
  using source_category =
      decltype(std::forward_like<Self>(std::declval<S &>()));

public:
  using sender_concept = sender_tag;

  explicit resource_schedule_sender(
      S source, std::shared_ptr<::sched_flow::memory::memory_resource>
                    resource) noexcept(std::is_nothrow_move_constructible_v<S>)
      : source_(std::move(source)), resource_{std::move(resource)} {}

  auto get_env() const noexcept {
    return resource_schedule_attributes<env_of_t<const S &>>{
        resource_, execution::get_env(source_)};
  }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return detail::discover_signatures<source_category<Self>, E...>();
  }

  template <class Self, receiver R>
    requires std::invocable<connect_t, source_category<Self>, R>
  decltype(auto) connect(this Self &&self, R &&receiver) noexcept(
      std::is_nothrow_invocable_v<connect_t, source_category<Self>, R>) {
    return execution::connect(std::forward_like<Self>(self.source_),
                              std::forward<R>(receiver));
  }

private:
  S source_;
  memory_resource_environment resource_;
};

} // namespace detail

template <class Env>
  requires std::constructible_from<std::decay_t<Env>, Env>
auto with_memory_resource(
    Env &&environment,
    std::shared_ptr<::sched_flow::memory::memory_resource>
        resource) noexcept(std::is_nothrow_constructible_v<std::decay_t<Env>,
                                                           Env>) {
  return env{detail::memory_resource_environment{std::move(resource)},
             std::forward<Env>(environment)};
}

// This selects the resource on the returned sender attributes. The underlying
// schedule operation still receives the connecting receiver environment.
template <scheduler Scheduler>
auto schedule_with_resource(
    Scheduler &&resource,
    std::shared_ptr<::sched_flow::memory::memory_resource>
        memory) noexcept(noexcept(detail::resource_schedule_sender{
    schedule(std::forward<Scheduler>(resource)), std::move(memory)})) {
  return detail::resource_schedule_sender{
      schedule(std::forward<Scheduler>(resource)), std::move(memory)};
}

} // namespace flow::execution
