#include "development_smt.hpp"
#include "scheduled-io-queue.hpp"

#include <flow/runtime.hpp>

#include <boost/ut.hpp>

#include <array>
#include <chrono>
#include <limits>
#include <optional>
#include <sched.h>
#include <source_location>
#include <type_traits>

namespace sf = flow;
namespace dev = sf::runtime_detail;

namespace {

void require(bool condition,
             std::source_location where = std::source_location::current()) {
  boost::ut::expect(condition, where) << boost::ut::fatal;
}

// Exercise every cursor, target slot and initial occupancy. The target is
// initially in the future, then becomes due while hot work is being refilled.
void scheduled_io_future_progress() {
  using namespace std::chrono_literals;

  using queue = dev::scheduled_io_queue;

  constexpr auto due = queue::time_point{1s};

  constexpr auto immediate = queue::time_point::min();

  const auto complete = [](void *, std::optional<sf::runtime_error>,
                           bool) noexcept {};

  const auto stopping = [](void *) noexcept { return false; };

  const auto all = (1U << queue::capacity) - 1U;

  std::size_t worst_rank{};

  for (std::size_t cursor = 0; cursor != queue::capacity; ++cursor) {
    for (std::size_t target = 0; target != queue::capacity; ++target) {
      for (unsigned mask = 0; mask <= all; ++mask) {
        queue work;
        const auto install = [&](std::size_t slot, queue::time_point time) {
          auto &entry = work.entries[slot];

          entry = {time, &entry, complete, stopping};
        };
        // Establish the requested cursor through a real selection.
        const auto seed = (cursor + queue::capacity - 1) % queue::capacity;
        install(seed, immediate);

        std::optional<queue::time_point> next;
        require(!(work.take(due - 2ns, false, next).context !=
                      &work.entries[seed] ||
                  next));

        for (std::size_t slot = 0; slot != queue::capacity; ++slot) {
          if (slot != target && (mask & (1U << slot)))
            install(slot, immediate);
        }

        install(target, due);

        // Just before expiry, the timer must remain queued even when the owner
        // selects immediate work. An empty-ready scan must also report due.
        std::optional<queue::time_point> future;

        const auto before = work.take(due - 1ns, false, future);
        require(!(before.context == &work.entries[target] || future != due ||
                  !work.entries[target].complete));

        if (before.complete) {
          for (std::size_t slot = 0; slot != queue::capacity; ++slot)
            if (before.context == &work.entries[slot])
              install(slot, immediate);
        }

        // Fill holes before the first eligible selection, then refill every
        // selected hot slot. The target cannot disappear or be selected twice.
        for (std::size_t slot = 0; slot != queue::capacity; ++slot)
          if (slot != target && !work.entries[slot].complete)
            install(slot, immediate);

        std::size_t rank{};

        for (std::size_t turn = 1; turn <= queue::capacity; ++turn) {
          std::optional<queue::time_point> remaining;

          const auto selected = work.take(due, false, remaining);
          require(!(!selected.complete || remaining));

          if (selected.context == &work.entries[target]) {
            require(!(work.entries[target].complete));

            rank = turn;

            break;
          }

          for (std::size_t slot = 0; slot != queue::capacity; ++slot)
            if (selected.context == &work.entries[slot])
              install(slot, immediate);
        }

        require(!(!rank));
        if (rank > worst_rank)
          worst_rank = rank;
      }
    }
  }
  require(!(worst_rank != queue::capacity));
}

void scheduled_io_progress() {
  using namespace std::chrono_literals;

  using queue = dev::scheduled_io_queue;

  const queue::time_point now{1s};

  const auto immediate = queue::time_point::min();

  const auto complete = [](void *, std::optional<sf::runtime_error>,
                           bool) noexcept {};

  const auto stopping = [](void *) noexcept { return false; };

  for (const auto occupied : {2U, 8U}) {
    for (const auto due : {immediate, now}) {
      queue work;

      for (std::size_t slot = 0; slot != occupied; ++slot) {
        auto &entry = work.entries[slot];
        entry = {slot + 1 == occupied ? due : immediate, &entry, complete,
                 stopping};
      }

      for (std::size_t turn = 0; turn != occupied; ++turn) {
        std::optional<queue::time_point> next;
        const auto selected = work.take(now, false, next);
        auto &entry = work.entries[turn];

        require(!(selected.context != &entry || entry.complete || next));

        // A callback immediately reuses the vacancy at its original index.
        entry = {immediate, &entry, complete, stopping};
      }
    }
  }

  queue timers;

  timers.entries[0] = {now + 5ms, &timers.entries[0], complete, stopping};
  timers.entries[1] = {immediate, &timers.entries[1], complete, stopping};

  std::optional<queue::time_point> next;
  require(!(timers.take(now, false, next).context != &timers.entries[1] ||
            next != now + 5ms));

  timers.entries[2] = {now + 2ms, &timers.entries[2], complete, stopping};

  next.reset();
  require(!(timers.take(now + 1ms, false, next).complete || next != now + 2ms));

  next.reset();
  require(!(timers.take(now + 2ms, false, next).context != &timers.entries[2] ||
            next != now + 5ms));

  next.reset();
  require(!(timers.take(now + 2ms, true, next).context != &timers.entries[0] ||
            next || timers.take(now + 2ms, true, next).complete));
}

} // namespace

void runtime_contract() {
  // Synthetic close error, independent of provider support for fault injection.
  const std::array<std::optional<sf::io::io_error>, 2> errors{
      std::nullopt, sf::io::io_error{}};

  const std::array stopped{
      sf::runtime_node_result{sf::graph::outcome::stopped}};
  require(!(dev::classify_flow({}, errors) !=
                sf::runtime_flow_failure_kind::failed ||
            dev::classify_flow(stopped, errors) !=
                sf::runtime_flow_failure_kind::failed));

  static_assert(noexcept(std::declval<sf::runtime &>().try_submit(
      sf::graph::description{}, {}, {}, {})));

  static_assert(noexcept(sf::make_runtime(sf::runtime_config{})));

  constexpr auto make_observing = &sf::make_runtime;

  constexpr auto requirements_observing = &sf::runtime_requirements;

  static_assert(
      noexcept(std::declval<sf::runtime const &>().shutdown_status()));

  static_assert(sf::native_detail::scheduler<sf::cpu::task_scheduler>);

  static_assert(sf::native_detail::scheduler<sf::cpu::vector_scheduler>);

  static_assert(sf::native_detail::scheduler<sf::io::scheduler>);

  const auto invalid = requirements_observing({});
  require(!(invalid || invalid.error().field != sf::runtime_field::agent_mode));

  using namespace std::chrono_literals;

  sf::runtime_config config{.agent_mode = sf::runtime_agent_mode::caller_driven,
                            .cpu = 0,
                            .adaptive_prefetch = sf::runtime_prefetch_config{
                                2ms, 4ms, 5ms, 1us, 1us, 1us, 3}};

  const auto invalid_policy = sf::runtime_requirements(config);
  require(!(invalid_policy || invalid_policy.error().field !=
                                  sf::runtime_field::adaptive_prefetch));

  config.adaptive_prefetch->trial_limit = 6ms;

  require(!(!sf::runtime_requirements(config)));

  auto resource = std::make_shared<sf::memory::worker_resource>();
  std::array resources{resource};
  config.worker_resources = resources;

  const auto caller_resources = sf::runtime_requirements(config);
  require(!(caller_resources || caller_resources.error().field !=
                                    sf::runtime_field::worker_resources));

  config.worker_resources = {};

  const sf::runtime_fixed_cpu_profile fixed{.rate = {1, 1, 1, 1},
                                            .burst = {514, 257, 64, 64}};

  const auto layout = sf::runtime_requirements_fixed_cpu(config, fixed);
  require(!(!layout || layout->bytes != requirements_observing(config)->bytes));

  const auto unbound = make_observing(config);
  require(!(unbound || unbound.error().field != sf::runtime_field::control));

  for (auto profile : {
           sf::runtime_fixed_cpu_profile{{1, 1, 0, 1}, fixed.burst},
           sf::runtime_fixed_cpu_profile{fixed.rate, {514, 257, 64, 63}},
           sf::runtime_fixed_cpu_profile{
               fixed.rate,
               {std::numeric_limits<std::uint64_t>::max(), 257, 64, 64}},
       }) {
    const auto plan = sf::runtime_requirements_fixed_cpu(config, profile);

    const auto owner = sf::make_runtime_fixed_cpu(config, profile);
    require(!(plan || owner || plan.error().field != sf::runtime_field::cpu ||
              owner.error().field != sf::runtime_field::cpu ||
              plan.error().cause !=
                  sf::initialization_failure::invalid_configuration ||
              owner.error().cause != plan.error().cause));
  }

  config.kernel_release = "example release";

  auto mismatch = sf::runtime_requirements(config);
  require(!(mismatch || mismatch.error().field != sf::runtime_field::provider));

  config.kernel_build = "example build";

  require(!(!sf::runtime_requirements(config)));

  config.development_probe = true;

  mismatch = sf::runtime_requirements(config);
  require(!(mismatch || mismatch.error().field != sf::runtime_field::provider));

  sf::runtime_config smt{.agent_mode = sf::runtime_agent_mode::runtime_owned,
                         .cpu = 0,
                         .authorized_threads = 4,
                         .development_probe = true};
  require(!(sf::runtime_requirements(smt) ||
            dev::development_smt_requirements(smt, {0, 1}) ||
            dev::development_smt_requirements(smt, {1, 0}) ||
            dev::development_smt_requirements(smt, {1, 3}) ||
            dev::development_smt_requirements(smt, {-1, 1})));

  auto ordinary_config = smt;

  ordinary_config.authorized_threads = 3;
  ordinary_config.worker_resources = resources;

  require(!(!sf::runtime_requirements(ordinary_config)));

  resources[0].reset();

  require(!(sf::runtime_requirements(ordinary_config)));

  ordinary_config.worker_resources = {};

  const auto ordinary = sf::runtime_requirements(ordinary_config);
  require(!(!ordinary));

  for (int peer = 1; peer != CPU_SETSIZE; ++peer) {
    if (const auto one = dev::development_smt_requirements(smt, {peer, 1})) {
      const auto two = dev::development_smt_requirements(smt, {peer, 2});
      require(!(!two || one->bytes != two->bytes ||
                one->bytes <= ordinary->bytes || one->threads != 4));

      break;
    }
  }
  cpu_set_t allowed{};
  require(!(::sched_getaffinity(0, sizeof(allowed), &allowed) != 0));

  for (int primary = 0; primary != CPU_SETSIZE; ++primary) {
    if (!CPU_ISSET(primary, &allowed))
      continue;
    const std::array one_cpu{primary};
    sf::runtime_config topology{
        .agent_mode = sf::runtime_agent_mode::runtime_owned,
        .cpu = primary,
        .authorized_threads = 3,
        .cpu_policy = sf::runtime_cpu_policy::one_worker_per_core,
        .allowed_worker_cpus = one_cpu};

    const auto single = sf::runtime_requirements(topology);

    if (!single &&
        single.error().cause == sf::initialization_failure::unsupported)
      break;
    require(!(!single || single->threads != 3 ||
              single->eligible_worker_cpus != 1 ||
              single->worker_cache_groups != 1));

    topology.cpu_policy = sf::runtime_cpu_policy::one_worker_per_logical_cpu;

    require(!(!sf::runtime_requirements_fixed_cpu(topology, fixed)));
    topology.io_cpu = CPU_SETSIZE;
    auto io_rejected = sf::runtime_requirements(topology);
    require(!(io_rejected ||
              io_rejected.error().field != sf::runtime_field::native_io));

    topology.io_cpu.reset();

    topology.retirement_cpu = -1;

    auto retirement_rejected = sf::runtime_requirements(topology);
    require(!(retirement_rejected || retirement_rejected.error().field !=
                                         sf::runtime_field::retirement));

    topology.retirement_cpu.reset();

    const std::array repeated{primary, primary};
    topology.allowed_worker_cpus = repeated;

    require(!(sf::runtime_requirements(topology)));
    const std::array invalid_cpus{primary, CPU_SETSIZE};
    topology.allowed_worker_cpus = invalid_cpus;

    require(!(sf::runtime_requirements(topology)));

    for (int denied = 0; denied != CPU_SETSIZE; ++denied) {
      if (CPU_ISSET(denied, &allowed))
        continue;
      const std::array outside_affinity{primary, denied};
      topology.allowed_worker_cpus = outside_affinity;

      const auto rejected = sf::runtime_requirements(topology);
      require(!(rejected || rejected.error().field != sf::runtime_field::cpu));

      break;
    }
    topology.allowed_worker_cpus = one_cpu;
    topology.agent_mode = sf::runtime_agent_mode::caller_driven;
    topology.authorized_threads = 0;

    require(!(sf::runtime_requirements(topology)));

    break;
  }
}

int main() {
  boost::ut::test("scheduled IO progress") = scheduled_io_progress;
  boost::ut::test("scheduled IO future progress") =
      scheduled_io_future_progress;
  boost::ut::test("runtime requirements and validation") = runtime_contract;

  return boost::ut::cfg<boost::ut::override>.run();
}
