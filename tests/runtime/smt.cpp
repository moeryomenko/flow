#include "state.hpp"

#include <flow/cpu/adaptive.hpp>

#include <boost/ut.hpp>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sched.h>
#include <source_location>
#include <string_view>
#include <thread>

namespace sf = flow;
namespace dev = sf::runtime_detail;
namespace workers = sf::cpu::workers;
using namespace std::chrono_literals;

namespace {

unsigned create_calls{};
unsigned join_calls{};
bool fail_second_create{};
std::array<pthread_t, 2> control_agents{};
} // namespace

int actual_pthread_create(pthread_t *, pthread_attr_t const *,
                          void *(*)(void *),
                          void *) asm("__real_pthread_create");
int wrapped_pthread_create(pthread_t *, pthread_attr_t const *,
                           void *(*)(void *),
                           void *) asm("__wrap_pthread_create");
int wrapped_pthread_create(pthread_t *thread, pthread_attr_t const *attr,
                           void *(*entry)(void *), void *context) {
  ++create_calls;
  if (fail_second_create && create_calls == 2)
    return EAGAIN;
  const auto status = actual_pthread_create(thread, attr, entry, context);

  if (!status && create_calls >= 3 && create_calls <= 4)
    control_agents[create_calls - 3] = *thread;

  return status;
}

int actual_pthread_join(pthread_t, void **) asm("__real_pthread_join");
int wrapped_pthread_join(pthread_t, void **) asm("__wrap_pthread_join");
int wrapped_pthread_join(pthread_t thread, void **result) {
  ++join_calls;

  return actual_pthread_join(thread, result);
}

namespace {

void hard_require(bool condition) {
  if (!condition)
    std::abort();
}

void require(bool condition,
             std::source_location where = std::source_location::current()) {
  boost::ut::expect(condition, where) << boost::ut::fatal;
}

int owner_results() {
  namespace native = sf::io::uring;

  std::atomic<unsigned> cpu_done{};

  std::atomic<unsigned> vector_result{};
  dev::turn work{cpu_done, vector_result};
  require(work.pending()); // Caller-driven turns never wait.
  work.may_wait = true;

  require(!work.pending() && !work.deadline()); // Notification-only wait.
  // Publish a second payload after the owner clears the only bit, while
  // its first completion is still being processed. No repair wake is needed.
  cpu_done.store(1, std::memory_order_release);

  std::atomic<bool> cleared{};

  unsigned payload{};
  std::jthread publish{[&] {
    cleared.wait(false);

    payload = 42;

    hard_require(cpu_done.fetch_or(2, std::memory_order_release) == 0);
    cpu_done.notify_one();
  }};

  unsigned consumed{};
  require(dev::drain_cpu_results(cpu_done, 2, [&](unsigned index) {
    require(index == consumed++);
    if (!index) {
      cleared.store(true);
      cleared.notify_one();

      cpu_done.wait(0, std::memory_order_relaxed);
    } else {
      require(payload == 42);
    }

    return true;
  }));

  publish.join();

  require(consumed == 2 && !work.pending());

  cpu_done.store(15, std::memory_order_release);

  consumed = 0;
  const auto next = [&](unsigned index) {
    require(index == consumed++);

    return true;
  };
  require(dev::drain_cpu_results(cpu_done, 2, next));
  require(cpu_done.load() == 12 && work.pending());
  require(dev::drain_cpu_results(cpu_done, 2, next));

  require(consumed == 4 && !work.pending());

  work.wait_until = native::clock::now();

  require(!work.pending());

  native::ring_owner ring{{.entries = 8, .commands = 1, .budgets = {}}};
  const auto started = ring.start_development_probe();

  if (!started) {
    const auto error = started.error().native_error;
    require(error == EPERM || error == EACCES || error == ENOSYS ||
            error == EOPNOTSUPP);
    return 77;
  }
  // Stall the first notifier after publication. A second result before
  // the last clear shares the pending interval. The park predicate must
  // see both even before a write, and a late wake must not consume reuse.
  std::atomic<bool> release{};
  std::jthread delayed{[&] {
    hard_require(cpu_done.fetch_or(1, std::memory_order_release) == 0);
    cpu_done.notify_one();

    release.wait(false);

    hard_require(ring.notify());
  }};
  cpu_done.wait(0);
  require(cpu_done.fetch_or(2, std::memory_order_release) == 1);

  require(ring.run_one(work) == native::turn_result::active);

  consumed = 0;

  require(dev::drain_cpu_results(cpu_done, 2, next));

  require(consumed == 2 && !work.pending());

  require(cpu_done.fetch_or(1, std::memory_order_release) == 0);

  const auto before = ring.wake_events();

  release.store(true);
  release.notify_one();

  delayed.join();

  for (unsigned i = 0; i != 256 && ring.wake_events() == before; ++i)
    require(ring.run_one(work) == native::turn_result::active);

  require(ring.wake_events() > before && work.pending());

  consumed = 0;

  require(dev::drain_cpu_results(cpu_done, 2, next));

  require(consumed == 1 && !work.pending());

  for (bool task : {true, false}) {
    // The managed scan happened before the producer published its result.
    // An expired wait makes an unintended park decision observable.
    const auto wakes = ring.wake_events();

    require(!work.pending());

    std::jthread producer{[&] {
      if (task)
        cpu_done.store(1, std::memory_order_release);
      else
        vector_result.store(2, std::memory_order_release);

      hard_require(ring.notify());
    }};
    producer.join();

    for (unsigned i = 0; i != 256 && ring.wake_events() == wakes; ++i)
      require(ring.run_one(work) == native::turn_result::active);

    require(ring.wake_events() > wakes);
    require(ring.run_one(work) == native::turn_result::active);

    cpu_done.store(0, std::memory_order_relaxed);
    vector_result.store(0, std::memory_order_relaxed);

    require(!work.pending());
    require(ring.run_one(work) == native::turn_result::deadline);
  }

  auto closing = ring.try_close();

  for (unsigned i = 0;
       i != 256 && closing == native::close_result::native_pending; ++i)
    closing = ring.try_close();

  require(closing == native::close_result::closed && !ring.notify());

  return 0;
}

void wait_for(auto predicate) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;

  while (!predicate()) {
    require(std::chrono::steady_clock::now() < deadline);

    std::this_thread::yield();
  }
}

int task_charge(bool fixed, bool strict = false) {
  namespace fl = sf::graph;

  using enum sf::runtime_charge_kind;
  using enum sf::runtime_lane;

  constexpr fl::route route{fl::domain::cpu, 0, 0};
  constexpr sf::runtime_cpu_charge affine{514, 257, 0, 0};
  constexpr sf::runtime_cpu_charge estimate_cost{1, 2, 64, 64};
  // One estimate and one affine tile drain every dimension. The refill
  // needed by a second tile exceeds the entire CTest timeout.
  constexpr sf::runtime_fixed_cpu_profile profile{{1, 1, 1, 1},
                                                  {515, 259, 64, 64}};

  sf::memory::root_account root;
  sf::memory::reclamation_domain reclamation;
  sf::runtime_control control;

  require(root.configure(192, 64, 3).has_value());
  require(reclamation.start({0, 1}).has_value());

  const int primary = ::sched_getcpu();
  require(primary >= 0 && primary < CPU_SETSIZE);
  cpu_set_t allowed{};
  CPU_SET(primary, &allowed);
  require(::sched_setaffinity(0, sizeof(allowed), &allowed) == 0);

  sf::runtime_config config{
      .agent_mode = sf::runtime_agent_mode::caller_driven,
      .cpu = primary,
      .development_probe = true,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control};
  config.require_task_charge = strict;
  const auto layout = fixed
                          ? sf::runtime_requirements_fixed_cpu(config, profile)
                          : sf::runtime_requirements(config);
  require(layout.has_value());

  void *allocation{};
  require(::posix_memalign(&allocation, layout->alignment, layout->bytes) == 0);
  const std::unique_ptr<void, decltype(&std::free)> backing{allocation,
                                                            &std::free};
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes};
  auto owner = fixed ? sf::make_runtime_fixed_cpu(config, profile)
                     : sf::make_runtime(config);
  if (!owner) {
    const auto error = owner.error();
    require(
        (error.field == sf::runtime_field::cpu &&
         error.cause == sf::initialization_failure::unsupported) ||
        (error.field == sf::runtime_field::native_io &&
         (error.cause == sf::initialization_failure::unsupported ||
          error.native_status == EPERM || error.native_status == EACCES ||
          error.native_status == ENOSYS || error.native_status == EOPNOTSUPP)));
    require(reclamation.finish().has_value());
    return 77;
  }

  auto &runtime = **owner;

  struct observation {
    unsigned calls{};
    unsigned deliveries{};
    fl::outcome result{};
    sf::inplace_stop_source *stop_inside{};
  } seen;

  const auto run = +[](void *context, fl::node_id, fl::stage const &) noexcept {
    auto &seen = *static_cast<observation *>(context);
    ++seen.calls;
    if (seen.stop_inside)
      hard_require(seen.stop_inside->request_stop());

    return fl::outcome::success;
  };
  const sf::runtime_flow_completion finish{
      &seen, +[](void *context, sf::runtime_flow_result result) noexcept {
        auto &seen = *static_cast<observation *>(context);
        hard_require(result.nodes.size() == 1);
        ++seen.deliveries;
        seen.result = result.nodes.front().outcome;
      }};

  const auto reject = [&](sf::runtime_charge_kind kind,
                          sf::runtime_cpu_charge charge, fl::node node) {
    const std::array nodes{node};
    const std::array<sf::runtime_stage, 1> stages{
        sf::runtime_task_stage{&seen, run, kind, charge}};
    const auto result =
        runtime.try_submit({nodes, {}, {}, {}}, stages, {}, finish);
    require(!result && result.error() == fl::flow_error::invalid_binding);
    require(!runtime.metrics().managed_slot_occupied);
  };

  const fl::node task{route, {}};
  if (strict)
    reject(unknown, {}, task);
  reject(unknown, {1}, task);
  reject(static_cast<sf::runtime_charge_kind>(255), {}, task);
  reject(declared, {515}, task);
  reject(estimate, {0, 258}, task);
  reject(declared, {0, 0, 65}, task);
  reject(estimate, {0, 0, 0, 65}, task);
  reject(declared, {1}, {{fl::domain::control, 0, 0}, {}});
  reject(estimate, {1}, {route, {}, fl::stage_kind::cleanup});
  require(!seen.calls && !seen.deliveries);

  enum class cancel { none, before, inside, queued_cpu, queued_io, shutdown };
  const auto exercise =
      [&](sf::runtime_stage binding, cancel action,
          std::span<fl::access const> accesses = {},
          std::span<sf::memory::reserve_request const> future = {}) {
        const auto *stage = std::get_if<sf::runtime_task_stage>(&binding);
        const bool queued = action == cancel::queued_cpu ||
                            action == cancel::queued_io ||
                            action == cancel::shutdown;
        const bool stopped = queued || action == cancel::before;
        sf::inplace_stop_source source;
        seen = {};
        if (action == cancel::inside)
          seen.stop_inside = &source;

        const std::array nodes{fl::node{route, accesses}};
        std::array<sf::runtime_stage, 1> stages{binding};
        if (queued && !stage) {
          // Hold the only graph slot with a task parked on depleted credits.
          sf::inplace_stop_source blocker;
          const std::array jobs{task};
          const std::array<sf::runtime_stage, 1> actions{
              sf::runtime_task_stage{&seen, run, declared, affine}};
          require(runtime
                      .try_submit({jobs, {}, {}, {}}, actions, {}, finish,
                                  blocker.get_token())
                      .has_value());
          require(runtime.drive(io, 1) == sf::runtime_progress::progress);
          require(runtime.drive(cpu, 1) == sf::runtime_progress::idle);

          const auto denied = runtime.try_submit(
              {nodes, {}, {}, future}, stages, {}, finish, source.get_token());
          require(!denied &&
                  denied.error() == fl::flow_error::frontier_exhausted);
          require(!seen.calls && !seen.deliveries);
          require(blocker.request_stop());
          require(runtime.drive(cpu, 1) == sf::runtime_progress::progress);
          wait_for([&] {
            static_cast<void>(runtime.drive(io, 1));
            return !runtime.metrics().managed_slot_occupied;
          });
          require(!seen.calls && seen.deliveries == 1 &&
                  seen.result == fl::outcome::stopped);
          seen = {};
        }

        const auto accepted = runtime.try_submit(
            {nodes, {}, {}, future}, stages, {}, finish, source.get_token());
        require(accepted.has_value());
        stages[0] = sf::runtime_task_stage{}; // Acceptance copied the plan.
        require(runtime.drive(io, 1) == sf::runtime_progress::progress);
        if (queued) {
          require(runtime.drive(cpu, 1) == sf::runtime_progress::idle);
          const auto usage = runtime.metrics().cpu;
          require(usage && usage->occupied_slots == 1 &&
                  !usage->active_permits && !seen.calls && !seen.deliveries);
        }
        if (action == cancel::shutdown)
          runtime.request_shutdown(sf::shutdown_mode::cancel);
        else if (stopped)
          require(source.request_stop());
        if (action == cancel::queued_io)
          static_cast<void>(runtime.drive(io, 1));

        require(runtime.drive(cpu, 1) == sf::runtime_progress::progress);
        wait_for([&] {
          static_cast<void>(runtime.drive(io, 1));
          return !runtime.metrics().managed_slot_occupied;
        });
        require(seen.calls == static_cast<unsigned>(stage && !stopped));
        require(seen.deliveries == 1 &&
                seen.result ==
                    (stopped ? fl::outcome::stopped : fl::outcome::success));

        std::array<sf::runtime_trace_event, sf::runtime_trace_capacity> trace{};
        const auto count =
            runtime.drain_trace(sf::runtime_trace_lane::cpu, trace);
        unsigned dispatches{};
        for (auto const &event : std::span{trace}.first(count)) {
          if (event.transition != sf::runtime_transition::dispatched)
            continue;
          ++dispatches;
          require(event.cpu_charge == (stage ? stage->charge : affine));
          if (stage)
            require(event.task_charge_kind == stage->charge_kind);
          else
            require(!event.task_charge_kind);
        }
        require(dispatches == static_cast<unsigned>(!stopped));
      };

  if (!strict)
    exercise(sf::runtime_task_stage{&seen, run}, cancel::none);
  exercise(sf::runtime_task_stage{&seen, run, declared, affine},
           cancel::before);
  exercise(sf::runtime_task_stage{&seen, run, estimate, estimate_cost},
           cancel::none);

  alignas(64) std::array<float, 16> input{}, output{};
  sf::memory::unit_slot from{root}, to{root};
  const std::array future{
      sf::memory::reserve_request{
          &from, std::as_writable_bytes(std::span{input}), 64, 64},
      sf::memory::reserve_request{
          &to, std::as_writable_bytes(std::span{output}), 64, 64}};
  const std::array accesses{
      fl::access{0, 0, 64, sf::memory::access_mode::read_only},
      fl::access{1, 0, 64, sf::memory::access_mode::read_write}};
  const auto kernel = sf::cpu::register_kernel(runtime.vector_scheduler(), {});
  require(kernel.has_value());
  exercise(sf::runtime_vector_stage{*kernel, 0, 1, {}, {2.F, 1.F}},
           cancel::none, accesses, future);
  require(output.front() == 1.F && output.back() == 1.F);

  const sf::runtime_task_stage charged{&seen, run, declared, affine};
  if (fixed) {
    exercise(charged, cancel::queued_cpu);
    exercise(charged, cancel::queued_io);
    if (strict) {
      // A fresh descriptor must not inherit stop or cost from a reused slot.
      exercise(sf::runtime_task_stage{&seen, run, declared, {}}, cancel::none);
      alignas(64) std::array<std::uint32_t, 16> table{}, starts{}, results{};
      sf::memory::unit_slot indices{root};
      const std::array buffers{
          sf::memory::reserve_request{
              &from, std::as_writable_bytes(std::span{table}), 64, 64},
          sf::memory::reserve_request{
              &to, std::as_writable_bytes(std::span{results}), 64, 64},
          sf::memory::reserve_request{
              &indices, std::as_writable_bytes(std::span{starts}), 64, 64}};
      const std::array ranges{
          accesses[0], accesses[1],
          fl::access{2, 0, 64, sf::memory::access_mode::read_only}};
      auto pair =
          sf::cpu::register_probe_pair(runtime.vector_scheduler(), 16, 4);
      require(pair.has_value());
      for (bool second : {false, true}) {
        sf::cpu::probe_selector selector{starts.size(), 16};
        if (second)
          require(selector.observe(100, 50));
        const auto mode = selector.current();
        const auto frozen = pair->select(mode);
        exercise(sf::runtime_vector_stage{frozen, 0, 1, 2, {}},
                 cancel::queued_io, ranges, buffers);
        require(selector.current() == mode);
        selector.reset();
        require(selector.current() == sf::cpu::probe_mode::fixed);
      }
      exercise(charged, cancel::shutdown);
    } else {
      exercise(sf::runtime_task_stage{&seen, run}, cancel::none);
    }
    const auto usage = runtime.metrics().cpu;
    require(usage && usage->modeled_traffic == sf::runtime_cpu_charge{});
    for (const auto credit : usage->root_token_credits)
      require(credit < 64ULL * 1'000'000'000);
  } else {
    exercise(charged, cancel::inside);
    const auto usage = runtime.metrics().cpu;
    require(usage && usage->modeled_traffic ==
                         sf::runtime_cpu_charge{1029, 516, 64, 64});
  }

  runtime.request_shutdown(sf::shutdown_mode::drain);
  constexpr std::array lanes{io, cpu, retirement};
  std::array<bool, lanes.size()> retired{};
  wait_for([&] {
    for (std::size_t i = 0; i != lanes.size(); ++i)
      if (!retired[i])
        retired[i] =
            runtime.drive(lanes[i], 4) == sf::runtime_progress::retired;
    return retired[0] && retired[1] && retired[2];
  });
  require(runtime.join() == sf::runtime_join::joined);
  owner = std::unexpected(sf::initialization_error{});
  require(reclamation.finish().has_value());

  return 0;
}

struct work {
  std::atomic<int> cpu{-1};
  std::atomic<bool> release{};
  std::atomic<bool> completed{};

  bool started() const noexcept { return cpu.load() >= 0; }

  void publish(sf::runtime_control &control) noexcept {
    const workers::work item{
        {sf::cpu::admission::service_class::normal, {}, {}},
        workers::placement::vector,
        this,
        +[](void *context) noexcept {
          auto &self = *static_cast<work *>(context);

          const auto cpu = ::sched_getcpu();
          hard_require(cpu >= 0);
          self.cpu.store(cpu);
          self.release.wait(false);
        },
        +[](void *context, workers::outcome outcome) noexcept {
          hard_require(outcome == workers::outcome::value);

          static_cast<work *>(context)->completed.store(true);
        }};
    wait_for([&] {
      const auto status = dev::state::publish_pool(&control, item);
      require(status == workers::publication::accepted ||
              status == workers::publication::busy);

      return status == workers::publication::accepted;
    });
  }

  void resume() noexcept {
    release.store(true);
    release.notify_one();
  }
};

auto run_sibling_trial(sf::runtime_config config,
                       dev::development_smt_config trial,
                       bool production = false, bool distinct = false) -> int {
  const std::array cpus{config.cpu, trial.sibling_cpu};

  if (production) {
    config.development_probe = false;
    config.cpu_policy =
        distinct ? sf::runtime_cpu_policy::one_worker_per_core
                 : sf::runtime_cpu_policy::one_worker_per_logical_cpu;
    config.allowed_worker_cpus = cpus;
    config.io_cpu = trial.sibling_cpu;
    config.retirement_cpu = config.cpu;
  }

  if (production && !distinct) {
    auto per_core = config;

    per_core.cpu_policy = sf::runtime_cpu_policy::one_worker_per_core;
    --per_core.authorized_threads;

    const auto one = sf::runtime_requirements(per_core);
    require(one && one->threads == 3);

    --per_core.authorized_threads;

    require(!sf::runtime_requirements(per_core));
  }

  std::array resources{std::make_shared<sf::memory::worker_resource>(),
                       std::make_shared<sf::memory::worker_resource>()};
  config.worker_resources = resources;
  auto duplicate = resources;
  duplicate[1] = duplicate[0];

  auto invalid_resources = config;

  invalid_resources.worker_resources = duplicate;

  require(!(production
                ? sf::runtime_requirements(invalid_resources)
                : dev::development_smt_requirements(invalid_resources, trial)));
  const auto make = [&] {
    return production ? sf::make_runtime(config)
                      : dev::make_development_smt_runtime(config, trial);
  };

  sf::memory::root_account root;

  sf::memory::reclamation_domain reclamation;

  sf::runtime_control control;

  require(root.configure(4096, 64, 1).has_value());

  require(reclamation.start({4096, 1}).has_value());

  const auto layout = production
                          ? sf::runtime_requirements(config)
                          : dev::development_smt_requirements(config, trial);

  require(layout.has_value());
  if (production)
    require(
        layout->eligible_worker_cpus == 2 && layout->worker_cache_groups >= 1 &&
        layout->worker_cache_groups <= 2 && layout->io_cpu == config.io_cpu &&
        layout->retirement_cpu == config.retirement_cpu);

  void *bytes{};
  require(::posix_memalign(&bytes, layout->alignment, layout->bytes) == 0);
  const std::unique_ptr<void, decltype([](void *p) { std::free(p); })> memory{
      bytes};
  config.backing = {static_cast<std::byte *>(bytes), layout->bytes};
  config.storage = {&root, &reclamation};
  config.control = &control;

  // Refuse the sibling's create call and verify that the primary is joined.
  create_calls = 0;
  join_calls = 0;
  fail_second_create = true;

  auto failed_sibling = make();

  fail_second_create = false;

  require(!failed_sibling && control.idle() && join_calls == 1);
  if (failed_sibling.error().cause == sf::initialization_failure::unsupported &&
      failed_sibling.error().field == sf::runtime_field::cpu) {
    require(create_calls == 1 && reclamation.finish().has_value());

    std::puts("Primary SMT worker does not support the required vector domain");

    return 77;
  }
  require(create_calls == 2 && failed_sibling.error().native_status == EAGAIN &&
          failed_sibling.error().field == sf::runtime_field::cpu);

  // A checkpoint after both CPU threads have started exercises their common
  // rollback before publishing the runtime and without requiring a ring.
  create_calls = 0;
  join_calls = 0;
  config.checkpoint = +[](void *, sf::runtime_startup_step step) noexcept {
    return step == sf::runtime_startup_step::start_retirement ? EAGAIN : 0;
  };
  auto unwound = make();

  require(!unwound && control.idle());
  if (unwound.error().cause == sf::initialization_failure::unsupported &&
      unwound.error().field == sf::runtime_field::cpu) {
    require(create_calls == 2 && join_calls == 2 &&
            reclamation.finish().has_value());

    std::puts("Sibling SMT worker does not support the required vector domain");

    return 77;
  }
  require(create_calls == 3 && join_calls == 3 &&
          unwound.error().native_status == EAGAIN &&
          unwound.error().field == sf::runtime_field::retirement);
  config.checkpoint = nullptr;

  {
    create_calls = 0;
    control_agents = {};

    auto owner = make();
    if (!owner) {
      const auto error = owner.error();

      require(control.idle());

      require(reclamation.finish().has_value());
      if (error.field == sf::runtime_field::native_io &&
          (error.cause == sf::initialization_failure::unsupported ||
           error.native_status == EPERM || error.native_status == EACCES ||
           error.native_status == ENOSYS ||
           error.native_status == EOPNOTSUPP)) {
        std::puts("SMT development provider is unavailable");

        return 77;
      }

      std::abort();
    }

    for (auto const &resource : resources)
      require(!resource->bind());

    if (production) {
      for (std::size_t index = 0; index != cpus.size(); ++index) {
        cpu_set_t effective{};
        require(::pthread_getaffinity_np(control_agents[index],
                                         sizeof(effective), &effective) == 0 &&
                CPU_COUNT(&effective) == 1 &&
                CPU_ISSET(cpus[index], &effective));
      }
    }
    work first;

    work second;

    first.publish(control);
    wait_for([&] { return first.started(); });

    second.publish(control);
    if (trial.permits == 2)
      wait_for([&] { return second.started(); });

    const auto sample = dev::observe_development_smt(*owner);

    if (production) {
      require(!sample);
    } else {
      require(sample && sample->primary_cpu == config.cpu &&
              sample->sibling_cpu == trial.sibling_cpu &&
              sample->active_permits == trial.permits &&
              sample->permit_limit == trial.permits);
    }

    (*owner)->request_shutdown(sf::shutdown_mode::drain);
    require(!(*owner)->shutdown_status().execution_quiescent);

    if (trial.permits == 1)
      require(!second.started());

    first.resume();

    wait_for([&] { return second.started(); });

    require(first.cpu == config.cpu || first.cpu == trial.sibling_cpu);

    require(second.cpu == config.cpu || second.cpu == trial.sibling_cpu);
    if (trial.permits == 2)
      require(first.cpu != second.cpu);

    second.resume();

    require((*owner)->join() == sf::runtime_join::joined);

    for (auto const &resource : resources) {
      require(resource->bind());

      resource->retire();
    }

    require(first.completed && second.completed);

    const auto drained = dev::observe_development_smt(*owner);
    require(production ? !drained : drained && drained->active_permits == 0);
  }
  require(control.idle());

  require(reclamation.finish().has_value());

  return 0;
}
} // namespace

int run_selected(int argc, char **argv) {
  if (argc == 2 && std::string_view{argv[1]} == "task-charge-observe")
    return task_charge(false);
  if (argc == 2 && std::string_view{argv[1]} == "task-charge-fixed")
    return task_charge(true);
  if (argc == 2 && std::string_view{argv[1]} == "task-charge-protected")
    return task_charge(true, true);
  if (argc == 2 && std::string_view{argv[1]} == "owner-results")
    return owner_results();

  cpu_set_t allowed{};
  require(::sched_getaffinity(0, sizeof(allowed), &allowed) == 0);

  sf::runtime_config config{.agent_mode = sf::runtime_agent_mode::runtime_owned,
                            .authorized_threads = 4,
                            .development_probe = true};

  const bool distinct = argc > 1 && std::string_view{argv[1]} == "distinct";

  for (int primary = 0; primary != CPU_SETSIZE; ++primary) {
    if (!CPU_ISSET(primary, &allowed))
      continue;
    config.cpu = primary;

    for (int peer = primary + 1; peer != CPU_SETSIZE; ++peer) {
      if (!CPU_ISSET(peer, &allowed))
        continue;
      if (distinct) {
        const std::array cpus{primary, peer};

        auto selection = config;

        selection.cpu_policy = sf::runtime_cpu_policy::one_worker_per_core;
        selection.allowed_worker_cpus = cpus;

        if (sf::runtime_requirements(selection))
          return run_sibling_trial(config, {peer, 2}, true, true);

        continue;
      }

      if (!dev::development_smt_requirements(config, {peer, 1}))
        continue;
      if (argc > 1)
        return run_sibling_trial(config, {peer, 1}, true);

      const auto first = run_sibling_trial(config, {peer, 1});

      return first ? first : run_sibling_trial(config, {peer, 2});
    }
  }

  std::puts(distinct
                ? "No supported distinct-core pair in the effective CPU set"
                : "No supported SMT sibling pair in the effective CPU set");

  return 77;
}

int main(int argc, char **argv) {
  int result{};
  const std::string_view selection = argc > 1 ? argv[1] : "development";
  boost::ut::test(selection) = [&] { result = run_selected(argc, argv); };

  const int status = boost::ut::cfg<boost::ut::override>.run();

  return status != 0 ? status : result;
}
