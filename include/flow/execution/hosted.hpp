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

} // namespace flow::execution
