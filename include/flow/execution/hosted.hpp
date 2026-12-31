#pragma once

#include <flow/cpu.hpp>
#include <flow/cpu/adaptive.hpp>
#include <flow/execution.hpp>
#include <flow/hosted.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <expected>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>

namespace flow::execution {

using ::flow::native_detail::fixed_pool_error;
using ::flow::native_detail::fixed_pool_placement;

namespace detail {

using native_loop_handle =
    decltype(std::declval<::flow::native_detail::run_loop &>().get_scheduler());
using native_loop_signatures =
    completion_signatures<set_value_t(), set_error_t(std::exception_ptr),
                          set_stopped_t()>;
using native_cpu_signatures =
    completion_signatures<set_value_t(),
                          set_error_t(::flow::native_detail::fixed_pool_error),
                          set_stopped_t()>;

class hosted_loop_scheduler {
public:
  using scheduler_concept = scheduler_tag;

  explicit hosted_loop_scheduler(native_loop_handle resource) noexcept
      : resource_(resource) {}

  auto schedule() const noexcept {
    return make_native_poll_sender<native_loop_signatures>(resource_.schedule(),
                                                           *this);
  }

  bool operator==(const hosted_loop_scheduler &) const noexcept = default;

  hosted_loop_scheduler
  query(get_completion_scheduler_t<set_value_t>) const noexcept {
    return *this;
  }

  hosted_loop_scheduler
  query(get_completion_scheduler_t<set_stopped_t>) const noexcept {
    return *this;
  }

  forward_progress_guarantee
  query(get_forward_progress_guarantee_t) const noexcept {
    return forward_progress_guarantee::weakly_parallel;
  }

private:
  native_loop_handle resource_;
};

template <>
inline constexpr bool uniform_transfer_stops<hosted_loop_scheduler> = true;

template <>
inline constexpr bool
    permits_completion_fallback<hosted_loop_scheduler, set_error_t> = false;

template <class Resource> class hosted_pool_scheduler {
public:
  using scheduler_concept = scheduler_tag;

  explicit hosted_pool_scheduler(Resource resource) noexcept
      : resource_(std::move(resource)) {}

  auto schedule() const noexcept {
    return make_native_poll_sender<native_cpu_signatures, true>(
        resource_.schedule(), *this);
  }

  hosted_pool_scheduler
  query(get_completion_scheduler_t<set_value_t>) const noexcept {
    return *this;
  }

  bool operator==(const hosted_pool_scheduler &) const noexcept = default;

  forward_progress_guarantee
  query(get_forward_progress_guarantee_t) const noexcept {
    return forward_progress_guarantee::weakly_parallel;
  }

private:
  friend auto kernel_resource(const hosted_pool_scheduler &scheduler) noexcept
    requires std::same_as<Resource, ::flow::cpu::vector_scheduler>
  {
    return scheduler.resource_;
  }
  Resource resource_;
};

template <class R>
inline constexpr bool inline_rejection<hosted_pool_scheduler<R>> = true;

} // namespace detail

inline auto as_scheduler(detail::native_loop_handle resource) noexcept {
  return detail::hosted_loop_scheduler(resource);
}

inline auto enqueue(detail::native_loop_handle resource) noexcept {
  return as_scheduler(resource).schedule();
}

inline auto enqueue(const detail::hosted_loop_scheduler &resource) noexcept {
  return resource.schedule();
}

class hosted_run_loop {
public:
  [[nodiscard]] auto get_scheduler() noexcept {
    return as_scheduler(loop_.get_scheduler());
  }

  void run() noexcept { loop_.run(); }
  void finish() noexcept { loop_.finish(); }

private:
  ::flow::native_detail::run_loop loop_;
};

inline auto as_scheduler(::flow::cpu::task_scheduler resource) noexcept {
  return detail::hosted_pool_scheduler{std::move(resource)};
}

inline auto as_scheduler(::flow::cpu::vector_scheduler resource) noexcept {
  return detail::hosted_pool_scheduler{std::move(resource)};
}

inline auto enqueue(const ::flow::cpu::task_scheduler &resource) noexcept {
  return detail::make_native_poll_sender<detail::native_cpu_signatures, true>(
      resource.schedule());
}

inline auto enqueue(const ::flow::cpu::vector_scheduler &resource) noexcept {
  return detail::make_native_poll_sender<detail::native_cpu_signatures, true>(
      resource.schedule());
}

template <class Resource>
auto enqueue(const detail::hosted_pool_scheduler<Resource> &resource) noexcept {
  return resource.schedule();
}

class fixed_thread_pool {
public:
  fixed_thread_pool(std::size_t workers, std::size_t capacity)
      : pool_(workers, capacity) {}

  fixed_thread_pool(std::size_t workers, std::size_t capacity,
                    fixed_pool_placement placement)
      : pool_(workers, capacity, placement) {}

  fixed_thread_pool(
      std::size_t workers, std::size_t capacity, fixed_pool_placement placement,
      std::span<std::shared_ptr<::flow::memory::worker_resource> const>
          resources)
      : pool_(workers, capacity, placement, resources) {}

  [[nodiscard]] auto get_scheduler() noexcept {
    return as_scheduler(pool_.get_scheduler());
  }

  [[nodiscard]] auto get_vector_scheduler() noexcept {
    return as_scheduler(pool_.get_vector_scheduler());
  }

  void finish() noexcept { pool_.finish(); }
  void join() noexcept { pool_.join(); }

private:
  ::flow::native_detail::fixed_thread_pool pool_;
};

using ::flow::native_detail::manual_timer_error;

class manual_execution_context {
  using Resource = ::flow::native_detail::manual_execution_context;
  Resource resource_;

  class scheduler_handle {
    using Handle = decltype(std::declval<Resource &>().get_scheduler());
    Handle handle_;

    template <class Source> auto bind(Source source) const noexcept {
      using Signatures = decltype(detail::public_signatures(
          typename Source::completion_signatures{}));

      return detail::make_native_poll_sender<Signatures>(std::move(source),
                                                         *this);
    }

  public:
    using scheduler_concept = scheduler_tag;
    explicit scheduler_handle(Handle handle) noexcept : handle_(handle) {}

    auto schedule() const noexcept { return bind(handle_.schedule()); }
    auto schedule_at(Resource::time_point deadline) const noexcept {
      return bind(handle_.schedule_at(deadline));
    }

    template <class D>
      requires requires(Handle h, D d) { h.schedule_after(d); }
    auto schedule_after(D delay) const noexcept {
      return bind(handle_.schedule_after(delay));
    }

    bool operator==(const scheduler_handle &) const noexcept = default;
    scheduler_handle
    query(get_completion_scheduler_t<set_value_t>) const noexcept {
      return *this;
    }

    forward_progress_guarantee
    query(get_forward_progress_guarantee_t) const noexcept {
      return forward_progress_guarantee::weakly_parallel;
    }
  };

public:
  using clock = Resource::clock;
  using time_point = Resource::time_point;
  using duration = Resource::duration;
  auto get_scheduler() noexcept {
    return scheduler_handle(resource_.get_scheduler());
  }
  [[nodiscard]] auto now() const noexcept { return resource_.now(); }
  [[nodiscard]] bool advance_to(time_point target) noexcept {
    return resource_.advance_to(target);
  }
  template <class D>
    requires requires(Resource &r, D d) { r.advance_by(d); }
  [[nodiscard]] bool advance_by(D amount) noexcept {
    return resource_.advance_by(amount);
  }
  bool run_one() noexcept { return resource_.run_one(); }
  std::size_t run_some(std::size_t n) noexcept { return resource_.run_some(n); }
  void run_until_idle() noexcept { resource_.run_until_idle(); }
  void finish() noexcept { resource_.finish(); }
};

template <>
inline constexpr bool detail::inline_rejection<
    decltype(std::declval<manual_execution_context &>().get_scheduler())> =
    true;

using vector_scheduler =
    detail::hosted_pool_scheduler<::flow::cpu::vector_scheduler>;
using task_pool_scheduler =
    detail::hosted_pool_scheduler<::flow::cpu::task_scheduler>;

struct get_vector_scheduler_t : forwarding_query_t {
  template <class Env>
    requires requires(const Env &environment, const get_vector_scheduler_t &q) {
      { auto(environment.query(q)) } noexcept -> std::same_as<vector_scheduler>;
    }
  vector_scheduler operator()(const Env &environment) const noexcept {
    return environment.query(*this);
  }

  template <class Env>
    requires(!detail::has_query<Env, get_vector_scheduler_t>) &&
            requires(const Env &environment) {
              { get_scheduler(environment) } -> std::same_as<vector_scheduler>;
            }
  vector_scheduler operator()(const Env &environment) const noexcept {
    return get_scheduler(environment);
  }
};

inline constexpr get_vector_scheduler_t get_vector_scheduler{};

[[nodiscard]] inline auto
register_kernel(const vector_scheduler &scheduler,
                ::flow::cpu::kernel_manifest manifest) noexcept {
  return ::flow::cpu::register_kernel(kernel_resource(scheduler), manifest);
}

[[nodiscard]] inline auto register_probe_pair(const vector_scheduler &scheduler,
                                              unsigned hops,
                                              unsigned rounds) noexcept
    -> std::expected<::flow::cpu::probe_pair, ::flow::cpu::kernel_error> {
  return ::flow::cpu::register_probe_pair(kernel_resource(scheduler), hops,
                                          rounds);
}

[[nodiscard]] inline auto
dispatch(const vector_scheduler &scheduler, ::flow::cpu::kernel_handle kernel,
         ::flow::cpu::kernel_bindings bindings,
         ::flow::cpu::dispatch_options options = {}) noexcept {
  auto source =
      ::flow::cpu::dispatch(kernel_resource(scheduler), std::move(kernel),
                            std::move(bindings), options);

  using Contract = detail::contract_of<decltype(source)>;

  using Signatures =
      decltype(detail::public_signatures(typename Contract::signatures{}));

  return detail::make_native_poll_sender<Signatures>(std::move(source),
                                                     scheduler);
}

namespace detail {
using vector_dispatch = decltype(execution::dispatch(
    std::declval<vector_scheduler>(), std::declval<cpu::kernel_handle>(), {}));

struct vector_input {
  cpu::kernel_handle kernel;
  cpu::kernel_bindings bindings;
  cpu::dispatch_options options;
};
struct vector_direct;
using vector_work = sender_expression<vector_direct, vector_input>;

template <class Self> struct vector_attributes {
  // Domain selection precedes proof of the successful completion site.
  template <class E>
  constexpr default_domain query(get_completion_domain_t<>,
                                 const E &) const noexcept {
    return {};
  }

  // The predecessor can select a different completion domain for a
  // borrowed environment. Recompute the overlay as well as its parent.
  template <class Parent> static consteval bool nested_route() {
    using Child = expression_child_t<Self>;

    using Overlay =
        let_overlay<set_value_t, Child, Parent, cpu::kernel_bindings>;

    using Inner = env<const Overlay &, let_parent_t<Overlay, Parent>>;

    return uniform_route_transform<vector_work, Inner, vector_work>;
  }

  template <class E> static consteval bool proven() {
    if constexpr (!uniform_route_transform<Self, E, Self> ||
                  !sender_in<Self, E>)
      return false;
    else if constexpr (count_signatures<set_value_t,
                                        completion_signatures_of_t<Self, E>> ==
                       0)
      return false;
    else if constexpr (std::same_as<Self, vector_work>)
      return true;
    else
      return nested_route<E>() &&
             nested_route<projected_env_t<E, std::type_identity_t>>() &&
             nested_route<projected_env_t<E, borrow_const>>() &&
             nested_route<projected_env_t<E, std::add_lvalue_reference_t>>();
  }

  template <class E>
    requires requires(const E &e) { get_vector_scheduler(e); } && (proven<E>())
  vector_scheduler query(get_completion_scheduler_t<set_value_t>,
                         const E &e) const noexcept {
    return get_vector_scheduler(e);
  }

  template <class Sig, class E>
    requires(!is_channel<set_value_t, Sig> || !proven<E>())
  constexpr std::true_type query(route_conflict<Sig>,
                                 const E &) const noexcept {
    return {};
  }
};

struct vector_direct {
  template <class Self> static constexpr auto get_attrs(const Self &) noexcept {
    return vector_attributes<Self>{};
  }

  template <class Self, class... E> static consteval auto signatures() {
    if constexpr (sizeof...(E) == 0)
      return dependent_signatures{};
    else if constexpr (requires {
                         get_vector_scheduler(std::declval<const E &>()...);
                       })
      return discover_signatures<vector_dispatch>();
    else
      return unavailable_signatures{};
  }

  template <class Self, receiver R>
  static auto connect(Self &&self, R &&receiver) noexcept(noexcept(
      std::declval<vector_dispatch>().connect(std::forward<R>(receiver)))) {
    auto scheduler = get_vector_scheduler(execution::get_env(receiver));
    auto &&input = std::forward<Self>(self).template get<0>();
    // The resource bridge is the operation itself. No scheduler hop or
    // extra operation state, even for an inline admission failure.
    return execution::dispatch(scheduler, std::forward_like<Self>(input.kernel),
                               std::forward_like<Self>(input.bindings),
                               input.options)
        .connect(std::forward<R>(receiver));
  }
};

struct vector_factory {
  cpu::kernel_handle kernel;
  cpu::dispatch_options options;

  template <std::same_as<cpu::kernel_bindings> B>
  auto operator()(B &bindings) && noexcept {
    return make_sender<vector_direct>(
        vector_input{std::move(kernel), std::move(bindings), options});
  }
};

struct vector_pipe : let_adaptor<vector_pipe, set_value_t> {
  template <class Self> static constexpr auto get_attrs(const Self &) noexcept {
    return vector_attributes<Self>{};
  }
};

struct bind_vector {
  template <sender S>
  auto operator()(S &&child, vector_factory factory) const
      noexcept(noexcept(make_sender<vector_pipe>(std::move(factory),
                                                 std::forward<S>(child)))) {
    return make_sender<vector_pipe>(std::move(factory), std::forward<S>(child));
  }
};
} // namespace detail

[[nodiscard]] inline auto
dispatch_on_vector(cpu::kernel_handle kernel, cpu::kernel_bindings bindings,
                   cpu::dispatch_options options = {}) noexcept {
  return detail::make_sender<detail::vector_direct>(
      detail::vector_input{std::move(kernel), std::move(bindings), options});
}

template <class Options>
  requires std::same_as<std::remove_cvref_t<Options>, cpu::dispatch_options>
[[nodiscard]] inline auto dispatch_on_vector(cpu::kernel_handle kernel,
                                             Options &&options) noexcept {
  return detail::bind_adaptor<detail::bind_vector>(
      detail::vector_factory{std::move(kernel), options});
}

[[nodiscard]] inline auto
dispatch_on_vector(cpu::kernel_handle kernel) noexcept {
  return execution::dispatch_on_vector(std::move(kernel),
                                       cpu::dispatch_options{});
}

} // namespace flow::execution
