#include "../../memory/adaptive_resource.hpp"
#include "fabric.hpp"
#include "hosted-parallel.hpp"
#include "kernels.hpp"

#include <sched-flow/detail/execution/wait-assist.hpp>
#include <sched-flow/hosted.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <cerrno>
#include <sched.h>
#endif

namespace sched_flow::native_detail {
namespace {
namespace admission = cpu::admission;
namespace workers = cpu::workers;
namespace kernels = cpu::kernels;

struct portable_agent {
  workers::fabric &fabric;
  std::size_t lane;
};

thread_local portable_agent *current_agent;

struct pool_size {
  std::size_t threads;
  std::size_t capacity;
};

struct backing {
  explicit backing(pool_size size, bool pinned)
      : slots(size.capacity),
        portable_core{static_cast<std::uint32_t>(size.threads)},
        physical_cores(pinned ? size.threads : 0),
        lanes(size.threads, workers::lane{0, true}) {
    if (pinned) {
      for (std::size_t index = 0; index != size.threads; ++index)
        lanes[index].core = index;
    }
  }

  auto cores() noexcept -> std::span<admission::core_state> {
    if (physical_cores.empty())
      return {&portable_core, 1};

    return physical_cores;
  }

  std::vector<workers::slot> slots;
  admission::core_state portable_core;
  std::vector<admission::core_state> physical_cores;
  std::vector<workers::lane> lanes;
};

auto pool_cpus(pool_size size, fixed_pool_placement placement)
    -> std::vector<int> {
  if (placement == fixed_pool_placement::portable)
    return {};
  if (placement != fixed_pool_placement::pinned_vector)
    throw std::invalid_argument("invalid fixed thread pool placement");

  auto cpus = kernels::distinct_cpus(size.threads);
  if (cpus.empty())
    throw std::runtime_error("cannot certify distinct Linux physical cores");

  return cpus;
}
} // namespace

struct fixed_thread_pool::impl {
  explicit impl(pool_size size, std::vector<int> cpus,
                std::vector<std::shared_ptr<memory::worker_resource>> resources)
      : storage(size, !cpus.empty()),
        fabric(storage.slots, storage.cores(), storage.lanes,
               {admission::mode::observe, {}, {}}, kernels::maximum_charge,
               static_cast<std::uint32_t>(size.threads), {}, {}),
        resources(std::move(resources)),
        started(static_cast<unsigned>(size.threads)) {
    if (cpus.empty() && this->resources.empty()) {
      threads.reserve(size.threads);
      try {
        for (std::size_t index = 0; index != size.threads; ++index) {
          threads.emplace_back([this, index] {
            portable_agent agent{fabric, index};
            current_agent = &agent;

            fabric.run(index);

            current_agent = nullptr;
          });
        }
      } catch (...) {
        join();
        throw;
      }

      return;
    }

    std::vector<std::optional<kernels::capabilities>> detected(cpus.size());

    std::vector<unsigned char> bound(size.threads);
    threads.reserve(size.threads);
    try {
      for (std::size_t index = 0; index != size.threads; ++index) {
        threads.emplace_back([this, index, &cpus, &detected, &bound] {
          if (!cpus.empty())
            detected[index] = kernels::pin_worker(cpus[index]);

          bool const is_bound =
              !this->resources.empty() && this->resources[index]->bind();
          if (is_bound && !cpus.empty() && detected[index])
            memory::detail::adaptive_resource_access::observe_core(
                *this->resources[index],
                static_cast<std::uint64_t>(cpus[index]));

          bound[index] = is_bound;

          if (started.fetch_sub(1, std::memory_order_release) == 1)
            started.notify_one();

          launch.wait(false, std::memory_order_acquire);

          if (is_bound) {
            workers::fabric::maintenance_hook hook{
                this, +[](void *context, std::size_t lane,
                          std::uint32_t free) noexcept {
                  auto &self = *static_cast<impl *>(context);

                  auto const deadline = std::chrono::steady_clock::now() +
                                        std::chrono::milliseconds(1);

                  auto const slabs = free ? 16U : 4U;

                  auto const blocks = free ? 4U : 2U;
                  for (unsigned i = 0; i != slabs; ++i) {
                    (void)self.resources[lane]->collect(blocks, 1);

                    if (std::chrono::steady_clock::now() >= deadline)
                      break;
                  }

                  memory::detail::adaptive_resource_access::service(
                      *self.resources[lane]);
                }};
            fabric.run(index, hook);
            this->resources[index]->retire();
          } else {
            fabric.run(index);
          }
        });
      }

      // Each release RMW belongs to the release sequence observed by this
      // acquire, so every worker's startup writes happen before inspection.
      for (auto remaining = started.load(std::memory_order_acquire);
           remaining != 0; remaining = started.load(std::memory_order_acquire))
        started.wait(remaining, std::memory_order_relaxed);

      if (!this->resources.empty() &&
          std::find(bound.begin(), bound.end(), 0) != bound.end())
        throw std::runtime_error("cannot bind worker resource");

      if (!cpus.empty()) {
        domain = {true, true, true};

        for (auto const &worker : detected) {
          if (!worker)
            throw std::runtime_error("cannot certify a pinned CPU worker");

          domain = kernels::intersect(domain, *worker);
        }
      }

      open_launch();
    } catch (...) {
      join();
      throw;
    }
  }

  ~impl() { join(); }

  void open_launch() noexcept {
    launch.store(true, std::memory_order_release);
    launch.notify_all();
  }

  void join() noexcept {
    fabric.finish();
    open_launch();

    for (auto &worker : threads) {
      if (worker.joinable())
        worker.join();
    }
  }

  backing storage;
  workers::fabric fabric;
  std::vector<std::shared_ptr<memory::worker_resource>> resources;
  std::vector<std::thread> threads;
  std::atomic<unsigned> started;
  std::atomic<bool> launch{};
  kernels::capabilities domain{};
};

fixed_thread_pool::fixed_thread_pool(std::size_t workers, std::size_t capacity)
    : fixed_thread_pool(workers, capacity, fixed_pool_placement::portable) {}

fixed_thread_pool::fixed_thread_pool(std::size_t workers, std::size_t capacity,
                                     fixed_pool_placement placement) {
  if (workers == 0 || workers > cpu::workers::fabric::max_lanes ||
      capacity == 0 || capacity > cpu::workers::fabric::max_slots)
    throw std::invalid_argument("invalid fixed thread pool size");

  pool_size const size{workers, capacity};
  impl_ = std::make_unique<impl>(
      size, pool_cpus(size, placement),
      std::vector<std::shared_ptr<memory::worker_resource>>{});
}

fixed_thread_pool::fixed_thread_pool(
    std::size_t workers, std::size_t capacity, fixed_pool_placement placement,
    std::span<std::shared_ptr<memory::worker_resource> const> resources) {
  if (workers == 0 || workers > cpu::workers::fabric::max_lanes ||
      capacity == 0 || capacity > cpu::workers::fabric::max_slots ||
      resources.size() != workers)
    throw std::invalid_argument("invalid fixed thread pool resources");
  for (std::size_t i = 0; i != resources.size(); ++i) {
    if (!resources[i])
      throw std::invalid_argument("invalid fixed thread pool resources");
    for (std::size_t j = 0; j != i; ++j)
      if (resources[i] == resources[j])
        throw std::invalid_argument("invalid fixed thread pool resources");
  }

  pool_size const size{workers, capacity};
  impl_ = std::make_unique<impl>(
      size, pool_cpus(size, placement),
      std::vector<std::shared_ptr<memory::worker_resource>>(resources.begin(),
                                                            resources.end()));
}

fixed_thread_pool::~fixed_thread_pool() = default;

auto fixed_thread_pool::get_scheduler() noexcept -> cpu::task_scheduler {
  return cpu::task_scheduler{*this};
}

auto fixed_thread_pool::get_vector_scheduler() noexcept
    -> cpu::vector_scheduler {
  return cpu::vector_scheduler{*this};
}

void fixed_thread_pool::finish() noexcept { impl_->fabric.finish(); }

void fixed_thread_pool::join() noexcept { impl_->join(); }

namespace {

auto pool_result(workers::publication result) noexcept
    -> detail::pool_publication {
  switch (result) {
  case workers::publication::accepted:
    return detail::pool_publication::accepted;
  case workers::publication::closed:
    return detail::pool_publication::closed;
  case workers::publication::full:
    return detail::pool_publication::full;
  case workers::publication::busy:
    return detail::pool_publication::busy;
  case workers::publication::invalid:
    std::terminate();
  }

  std::terminate();
}

} // namespace

auto fixed_thread_pool::submit(detail::fixed_pool_work &work,
                               bool vector) noexcept
    -> detail::pool_publication {
  return pool_result(impl_->fabric.publish(
      {{admission::service_class::normal, {}, {}},
       vector ? workers::placement::vector : workers::placement::task,
       &work,
       nullptr,
       +[](void *context, workers::outcome outcome) noexcept {
         if (outcome != workers::outcome::value)
           std::terminate();

         auto &scheduled = *static_cast<detail::fixed_pool_work *>(context);

         scheduled.complete(scheduled, false);
       }},
      true));
}

auto hosted_parallel_access::default_width() noexcept -> std::size_t {
#if defined(__linux__)
  cpu_set_t allowed;
  if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
    return std::clamp<std::size_t>(CPU_COUNT(&allowed), 1,
                                   workers::fabric::max_lanes);
  }
  // A kernel configured for CPU IDs beyond cpu_set_t needs a larger mask.
  for (auto count = 2 * CPU_SETSIZE; errno == EINVAL && count <= 65536;
       count *= 2) {
    std::unique_ptr<cpu_set_t, decltype(&std::free)> mask(CPU_ALLOC(count),
                                                          std::free);
    if (!mask)
      break;
    auto const bytes = CPU_ALLOC_SIZE(count);
    if (sched_getaffinity(0, bytes, mask.get()) == 0) {
      return std::clamp<std::size_t>(CPU_COUNT_S(bytes, mask.get()), 1,
                                     workers::fabric::max_lanes);
    }
  }
#endif
  return std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1,
                                 workers::fabric::max_lanes);
}

auto hosted_parallel_access::default_capacity() noexcept -> std::size_t {
  return workers::fabric::max_slots;
}

auto hosted_parallel_access::publish(fixed_thread_pool &pool,
                                     hosted_parallel_work &work) noexcept
    -> detail::pool_publication {
  return pool_result(pool.impl_->fabric.publish_callback(
      {{admission::service_class::normal, {}, {}},
       workers::placement::task,
       &work,
       nullptr,
       +[](void *context, workers::outcome outcome) noexcept {
         if (outcome != workers::outcome::value || current_agent == nullptr)
           std::terminate();

         auto &scheduled = *static_cast<hosted_parallel_work *>(context);

         scheduled.complete(scheduled, current_agent);
       }}));
}

bool hosted_parallel_access::help_or_arm(
    void *context, std::atomic<unsigned> &event) noexcept {
  auto &agent = *static_cast<portable_agent *>(context);
  return agent.fabric.help_or_arm(agent.lane, event);
}

void hosted_parallel_access::disarm(void *context,
                                    std::atomic<unsigned> &event) noexcept {
  auto &agent = *static_cast<portable_agent *>(context);

  agent.fabric.disarm_assist(agent.lane, event);
}

} // namespace sched_flow::native_detail

namespace flow::execution::detail {

wait_assist hosted_wait_assist() noexcept {
  using ::sched_flow::native_detail::current_agent;

  using ::sched_flow::native_detail::hosted_parallel_access;

  return {current_agent, hosted_parallel_access::help_or_arm,
          hosted_parallel_access::disarm};
}

} // namespace flow::execution::detail

namespace sched_flow::cpu::detail {

auto kernel_access::hosted_domain(
    native_detail::fixed_thread_pool const &pool) noexcept
    -> kernels::capabilities {
  return pool.impl_->domain;
}

auto kernel_access::hosted_publish(native_detail::fixed_thread_pool &pool,
                                   workers::work const &work) noexcept
    -> workers::publication {
  return pool.impl_->fabric.publish(work, true);
}

} // namespace sched_flow::cpu::detail
