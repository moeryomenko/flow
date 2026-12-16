#include "managed_lifecycle_probe.hpp"

#include <sched-flow/detail/native-execution.hpp>
#include <sched-flow/hosted.hpp>
#include <sched-flow/runtime.hpp>
#include <sched-flow/detail/native-wait.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <iostream>
#include <memory>
#include <optional>
#include <sched.h>
#include <semaphore>
#include <span>
#include <stdexcept>
#include <string_view>
#include <sys/resource.h>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace {
namespace sf = sched_flow;
namespace ex = sched_flow::native_detail;
namespace dev = sf::runtime_detail;
using clock_type = std::chrono::steady_clock;
using ns = std::chrono::nanoseconds;
constexpr std::uint32_t affine_max_elements = 1U << 24;

auto number(std::string_view text) -> std::uint32_t {
  std::uint32_t value{};

  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size())
    throw std::invalid_argument("expected an unsigned integer");

  return value;
}

auto kernel(std::uint64_t value, std::uint32_t steps) noexcept
    -> std::uint64_t {
  for (std::uint32_t i = 0; i != steps; ++i) {
    value ^= value >> 12;
    value ^= value << 25;
    value ^= value >> 27;
    value *= 2685821657736338717ULL;
  }

  return value;
}

template <typename Execute>
auto batch(std::uint32_t count, Execute execute) -> std::uint64_t {
  std::uint64_t result = 0;
  for (std::uint32_t i = 0; i != count; ++i)
    result += execute(static_cast<std::uint64_t>(i) + 1);

  return result;
}

auto cpu_time() -> ns {
  rusage usage{};
  if (::getrusage(RUSAGE_SELF, &usage) != 0)
    throw std::runtime_error("getrusage failed");
  const auto nanos = [](timeval time) {
    return std::chrono::seconds{time.tv_sec} +
           std::chrono::microseconds{time.tv_usec};
  };

  return nanos(usage.ru_utime) + nanos(usage.ru_stime);
}

struct receiver {
  using receiver_concept = ex::receiver_t;

  std::uint64_t *result;
  bool *complete;

  auto get_env() const noexcept -> ex::empty_env { return {}; }

  void set_value(std::uint64_t value) && noexcept {
    *result = value;
    *complete = true;
  }
  void set_stopped() && noexcept { std::terminate(); }
};

struct stop_receiver {
  using receiver_concept = ex::receiver_t;

  struct environment {
    sched_flow::inplace_stop_token token;
    auto query(sched_flow::get_stop_token_t) const noexcept { return token; }
  };

  environment env;
  bool *stopped;

  auto get_env() const noexcept -> environment { return env; }
  void set_value() && noexcept { std::terminate(); }
  void set_stopped() && noexcept { *stopped = true; }
};

template <typename Sender, typename Drive>
auto complete_value(Sender &&source, Drive drive) -> std::uint64_t {
  std::uint64_t result{};

  bool complete = false;
  auto operation =
      ex::connect(std::forward<Sender>(source), receiver{&result, &complete});
  ex::start(operation);
  drive();
  if (!complete)
    throw std::runtime_error("sender did not complete");

  return result;
}

struct caller_trace {
  std::optional<dev::managed_lifecycle_identity> identity;
  std::optional<clock_type::time_point> offer_begin, api_return, consumer_enter,
      result_published, caller_done;
  std::optional<ns> end_to_terminal, turn_to_handoff;
};

using event = dev::managed_lifecycle_event;
constexpr auto phase_count = static_cast<std::size_t>(event::tail_complete) + 1;

struct runtime_trace {
  std::optional<dev::managed_lifecycle_identity> identity;
  std::array<std::optional<clock_type::time_point>, phase_count> points{};
};

struct sample {
  ns wall;
  ns cpu;
  std::uint64_t checksum;
  std::uint64_t busy_retries{};
  std::uint64_t full_retries{};
  std::uint64_t offered{};
  std::uint64_t accepted{};
  std::uint64_t delivered{};
  std::uint64_t confirmed_tails{};
  std::uint64_t generation{};
  ns complete_wall{};
  ns complete_cpu{};
  ns shutdown{};
  ns idle_wall{};
  ns idle_cpu{};
  std::array<std::uint64_t, 3> trace_losses{};
  std::uint64_t endpoint_losses{};
  clock_type::time_point fence_observed{};
  std::vector<caller_trace> caller_trace_rows{};
  std::vector<runtime_trace> runtime_trace_rows{};
};

struct unsupported : std::runtime_error {
  using std::runtime_error::runtime_error;
};

template <typename Execute>
auto measure(std::uint32_t count, Execute execute) -> sample {
  const auto cpu_begin = cpu_time();

  const auto wall_begin = clock_type::now();
  const auto checksum = batch(count, execute);
  const auto wall_end = clock_type::now();

  return {std::chrono::duration_cast<ns>(wall_end - wall_begin),
          cpu_time() - cpu_begin, checksum};
}

template <typename Execute>
auto measure_scheduler(auto scheduler, std::uint32_t count, Execute execute)
    -> sample {
  std::uint64_t retries{};
  auto result = measure(count, [&](std::uint64_t seed) {
    clock_type::time_point deadline{};

    for (;;) {
      try {
        auto source = ex::then(ex::schedule(scheduler),
                               [=]() noexcept { return execute(seed); });

        return std::get<0>(
            sf::wait_detail::sync_wait(std::move(source)).value());
      } catch (ex::fixed_pool_error error) {
        const auto now = clock_type::now();
        if (deadline == clock_type::time_point{})
          deadline = now + std::chrono::seconds{1};
        if (error != ex::fixed_pool_error::busy || now >= deadline)
          throw std::runtime_error(
              "managed lifecycle sender did not accept work");

        ++retries;

        std::this_thread::yield();
      }
    }
  });
  result.busy_retries = retries;

  return result;
}

struct reclamation_session {
  sf::memory::reclamation_domain domain;

  reclamation_session() {
    if (!domain.start({0, 1}))
      throw std::runtime_error("managed lifecycle reclamation setup failed");
  }

  ~reclamation_session() {
    if (!domain.finish())
      std::terminate();
  }
};

template <typename Execute>
auto with_runtime(Execute execute, std::size_t extra_bytes = 0) -> sample {
  const auto cpu = ::sched_getcpu();
  if (cpu < 0)
    throw unsupported("no effective CPU for managed scheduler");

  sf::memory::root_account account;
  if (!account.configure(4096 + extra_bytes, 1, extra_bytes ? 3 : 1))
    throw std::runtime_error("managed lifecycle storage setup failed");

  reclamation_session reclamation;

  sf::runtime_control control;
  sf::runtime_config config{
      .agent_mode = sf::runtime_agent_mode::runtime_owned,
      .cpu = cpu,
      .authorized_threads = 3,
      .development_probe = true,
      .storage = {.account = &account, .reclamation = &reclamation.domain},
      .control = &control};

  const auto layout = sf::runtime_requirements(config);
  if (!layout)
    throw unsupported("managed lifecycle runtime layout unavailable");

  void *allocation{};
  if (::posix_memalign(&allocation, layout->alignment, layout->bytes) != 0)
    throw std::runtime_error("managed lifecycle backing allocation failed");

  const std::unique_ptr<void, decltype(&std::free)> backing(allocation,
                                                            &std::free);
  config.backing = {static_cast<std::byte *>(backing.get()), layout->bytes};

  auto owner = sf::make_runtime(config);
  if (!owner) {
    const auto error = owner.error();
    if (error.cause == sf::initialization_failure::unsupported ||
        (error.cause == sf::initialization_failure::native_failure &&
         (error.native_status == EPERM || error.native_status == EACCES ||
          error.native_status == ENOSYS)))
      throw unsupported("managed lifecycle runtime provider unavailable");
    throw std::runtime_error("managed lifecycle runtime startup failed");
  }
  auto &runtime = **owner;

  sample result;
  try {
    result = execute(runtime, account);
  } catch (...) {
    runtime.request_shutdown(sf::shutdown_mode::cancel);

    if (runtime.join() != sf::runtime_join::joined)
      std::terminate();

    throw;
  }

  const auto shutdown_begin = clock_type::now();

  runtime.request_shutdown(sf::shutdown_mode::drain);

  if (runtime.join() != sf::runtime_join::joined)
    std::terminate();

  result.shutdown = clock_type::now() - shutdown_begin;

  return result;
}

constexpr sf::flow::route flow_cpu{sf::flow::domain::cpu, 0, 0};

void verify_flow_success(
    std::span<const sf::runtime_node_result> nodes) noexcept {
  if (nodes.size() != 1 || nodes.front().outcome != sf::flow::outcome::success)
    std::abort();
}

struct flow_fixture {
  std::binary_semaphore complete{0};
  dev::managed_tail_counter tails;
  caller_trace *current{};
  std::vector<caller_trace> caller_rows;
  std::vector<runtime_trace> runtime_rows;
  std::uint64_t losses{};
  dev::managed_lifecycle_probe probe{
      this, +[](void *context, dev::managed_lifecycle_identity) noexcept {
        static_cast<flow_fixture *>(context)->tails.publish();
      }};

  void consumer_enter() noexcept {
    if (current)
      current->consumer_enter = clock_type::now();
  }

  void publish(std::span<const sf::runtime_node_result> nodes) noexcept {
    verify_flow_success(nodes);

    if (current)
      current->result_published = clock_type::now();

    complete.release();
  }

  void prepare_trace(std::uint32_t count) {
    caller_rows.resize(count);
    runtime_rows.resize(count);

    probe.trace = +[](void *context, dev::managed_lifecycle_identity identity,
                      event phase, clock_type::time_point time) noexcept {
      auto &self = *static_cast<flow_fixture *>(context);

      const auto slot = self.tails.count();
      if (slot >= self.runtime_rows.size()) {
        ++self.losses;
        return;
      }

      auto &row = self.runtime_rows[slot];

      auto &point = row.points[static_cast<std::size_t>(phase)];

      if (point || (row.identity && *row.identity != identity)) {
        ++self.losses;
        return;
      }

      row.identity = identity;
      point = time;
    };
  }
};

struct flow_sender_receiver {
  using receiver_concept = ex::receiver_t;
  flow_fixture &fixture;
  sf::flow::flow_handle &identity;
  std::optional<sf::flow::flow_error> &rejection;

  void set_value(sf::runtime_flow_report &&report) && noexcept {
    fixture.consumer_enter();
    identity = report.identity;
    fixture.publish(report.nodes());
  }
  void set_error(sf::flow::flow_error error) && noexcept { rejection = error; }
  void set_error(sf::runtime_flow_failure &&) && noexcept {
    std::fputs("managed sender failed after admission\n", stderr);
    std::abort();
  }
  void set_stopped() && noexcept { std::abort(); }
};

auto submit_sender(sf::runtime &runtime, sf::runtime_flow_submission_view view,
                   flow_fixture &fixture, clock_type::time_point deadline,
                   caller_trace *trace)
    -> std::expected<sf::flow::flow_handle, sf::flow::flow_error> {
  sf::flow::flow_handle identity;

  std::optional<sf::flow::flow_error> rejection;
  auto operation =
      ex::connect(runtime.submit_flow(view),
                  flow_sender_receiver{fixture, identity, rejection});
  ex::start(operation);

  if (trace)
    trace->api_return = clock_type::now();

  if (rejection)
    return std::unexpected(*rejection);
  if (!fixture.complete.try_acquire_until(deadline)) {
    std::fputs("managed sender notification timed out\n", stderr);
    std::abort();
  }

  return identity;
}

template <typename Submit, typename Result>
auto measure_flow(sf::runtime &runtime, flow_fixture &fixture,
                  std::uint32_t count, bool trace, bool sender, Submit submit,
                  Result result_value) -> sample {
  using namespace std::chrono_literals;

  using enum sf::runtime_transition;

  using enum sf::runtime_trace_lane;

  const sf::runtime_flow_completion completion{
      &fixture, +[](void *context, sf::runtime_flow_result result) noexcept {
        auto &fixture = *static_cast<flow_fixture *>(context);

        fixture.consumer_enter();
        fixture.publish(result.nodes);
      }};
  sample result{};

  if (trace) {
    fixture.prepare_trace(count);

    const auto before_wall = clock_type::now();

    const auto before_cpu = cpu_time();

    std::this_thread::sleep_for(250ms);

    result.idle_cpu = cpu_time() - before_cpu;
    result.idle_wall = clock_type::now() - before_wall;
  }

  result.generation = dev::observe_managed_lifecycle(runtime, fixture.probe);

  const auto record = [&](caller_trace &row, sf::flow::flow_handle accepted,
                          clock_type::time_point turn_begin) {
    std::array<sf::runtime_trace_event, sf::runtime_trace_capacity> events{};
    const auto drain = [&](sf::runtime_trace_lane lane, auto receive) {
      for (auto const &entry :
           std::span{events}.first(runtime.drain_trace(lane, events)))
        if (entry.flow == accepted)
          receive(entry);
    };
    std::optional<clock_type::time_point> ended, terminal;
    drain(submission, [](const auto &) {});
    drain(cpu, [&](const auto &entry) {
      if (entry.transition == execution_ended)
        ended = entry.time;
    });
    drain(io, [&](const auto &entry) {
      if (entry.transition == node_terminal)
        terminal = entry.time;
      if (entry.transition == receiver_delivered) {
        row.identity = dev::managed_lifecycle_identity{entry.owner_generation,
                                                       entry.offer, entry.flow};
        row.turn_to_handoff = entry.time - turn_begin;
      }
    });
    if (ended && terminal)
      row.end_to_terminal = *terminal - *ended;
  };

  const auto cpu_begin = cpu_time();

  const auto wall_begin = clock_type::now();
  for (std::uint64_t turn = 1; turn <= count; ++turn) {
    const auto turn_begin = clock_type::now();
    const auto deadline = turn_begin + 5s;

    auto *row = trace ? &fixture.caller_rows[turn - 1] : nullptr;
    if (row)
      fixture.current = row;

    sf::flow::flow_handle identity;

    for (;;) {
      auto accepted = submit(turn, [&](sf::runtime_flow_submission_view view) {
        if (row)
          row->offer_begin = clock_type::now();
        if (sender)
          return submit_sender(runtime, view, fixture, deadline, row);

        auto offered =
            runtime.try_submit(view.plan, view.stages, view.files, completion);

        if (row)
          row->api_return = clock_type::now();

        return offered;
      });
      if (accepted) {
        identity = *accepted;
        break;
      }
      if (accepted.error() == sf::flow::flow_error::contended)
        ++result.busy_retries;
      else if (accepted.error() == sf::flow::flow_error::frontier_exhausted)
        ++result.full_retries;
      else
        throw std::runtime_error("managed graph rejected valid work");
      if (clock_type::now() >= deadline)
        throw std::runtime_error("managed graph admission did not progress");

      std::this_thread::yield();
    }

    if (!sender && !fixture.complete.try_acquire_until(deadline)) {
      std::fputs("managed callback notification timed out\n", stderr);
      std::abort();
    }

    result.checksum += result_value(turn);
    if (row) {
      row->caller_done = clock_type::now();
      record(*row, identity, turn_begin);
    }
  }
  const auto caller_end = clock_type::now();
  result.wall = caller_end - wall_begin;
  result.cpu = cpu_time() - cpu_begin;

  if (!fixture.tails.wait_until(count, caller_end + 5s))
    throw std::runtime_error("managed runtime tail count did not match batch");

  result.fence_observed = clock_type::now();
  result.complete_wall = result.fence_observed - wall_begin;
  result.complete_cpu = cpu_time() - cpu_begin;
  result.confirmed_tails = fixture.tails.count();

  const auto metrics = runtime.metrics();

  const auto &offers = metrics.offers;

  if (offers.accepted != count || offers.delivered != count ||
      offers.rejected != result.busy_retries + result.full_retries ||
      offers.offered != count + result.busy_retries + result.full_retries ||
      result.confirmed_tails != offers.accepted)
    throw std::runtime_error("managed graph counts differ from the offers");

  result.offered = offers.offered;
  result.accepted = offers.accepted;
  result.delivered = offers.delivered;

  if (trace) {
    for (std::size_t lane = 0; lane != result.trace_losses.size(); ++lane)
      result.trace_losses[lane] = metrics.trace_losses[lane];

    result.endpoint_losses = fixture.losses;

    for (std::size_t i = 0; i != count; ++i) {
      const auto &caller = fixture.caller_rows[i];
      if (!caller.identity ||
          caller.identity != fixture.runtime_rows[i].identity)
        ++result.endpoint_losses;
    }
  }

  return result;
}

auto measure_affine(std::string_view path, std::uint32_t count,
                    std::uint32_t elements, std::uint32_t seed = 0,
                    bool trace = false) -> sample {
  if (!elements || elements > affine_max_elements)
    throw std::invalid_argument(
        "affine geometry exceeds the bounded element count");

  std::array buffers{std::vector<float>(elements),
                     std::vector<float>(elements)};
  for (std::uint32_t i = 0; i != elements; ++i)
    buffers[0][i] = static_cast<float>((i + seed) % 1024);

  const auto transform = [&](std::uint64_t turn) noexcept {
    const auto source = (turn - 1) % 2;
    std::ranges::transform(buffers[source], buffers[1 - source].begin(),
                           [](float value) { return value + 1.0F; });

    return turn;
  };

  const bool sender = path == "flow-ves-sender";
  const bool managed_flow = sender || path == "flow-ves";
  // Keep completion and probe storage alive through the owned lane join.
  flow_fixture fixture;
  const auto execute = [&](sf::runtime &runtime,
                           sf::memory::root_account &runtime_account) {
    if (path == "affine-ts")
      return measure_scheduler(runtime.task_scheduler(), count, transform);

    auto scheduler = runtime.vector_scheduler();

    const auto handle = sf::cpu::register_kernel(scheduler, {});
    if (!handle)
      throw unsupported("registered affine kernel unavailable");

    namespace memory = sf::memory;

    memory::root_account separate;
    auto &root = managed_flow ? runtime_account : separate;

    const auto length = elements * sizeof(float);
    if (!managed_flow && !root.configure(2 * length, 1, 2))
      throw std::runtime_error("cannot configure affine buffers");

    memory::unit_slot first(root), second(root);
    const std::array requests{
        memory::reserve_request{&first,
                                std::as_writable_bytes(std::span{buffers[0]}),
                                length, alignof(float)},
        memory::reserve_request{&second,
                                std::as_writable_bytes(std::span{buffers[1]}),
                                length, alignof(float)}};

    std::array<memory::reservation, 2> reservations;
    if (!root.try_reserve(requests, reservations))
      throw std::runtime_error("cannot reserve affine buffers");

    const std::array leases{reservations[0].materialize(),
                            reservations[1].materialize()};

    if (managed_flow) {
      using namespace sf::flow;

      using enum memory::access_mode;

      const std::array accesses{access{0, 0, length, read_only},
                                access{1, 0, length, read_write}};
      const std::array nodes{node{flow_cpu, accesses}};

      const std::array<sf::runtime_stage, 1> stages{sf::runtime_vector_stage{
          *handle, 0, 1, {}, {.scale = 1.0F, .bias = 1.0F}}};

      return measure_flow(
          runtime, fixture, count, trace, sender,
          [&](std::uint64_t turn, auto offer) {
            const auto &in = leases[(turn - 1) % 2];
            const auto &out = leases[turn % 2];

            const std::array bound{binding{&in, in.identity()},
                                   binding{&out, out.identity()}};

            return offer({{nodes, {}, bound, {}}, stages});
          },
          [](std::uint64_t turn) { return turn; });
    }

    const std::array bindings{
        sf::cpu::kernel_bindings{
            memory::const_buffer_lease::slice(leases[0], 0, length).value(),
            leases[1]},
        sf::cpu::kernel_bindings{
            memory::const_buffer_lease::slice(leases[1], 0, length).value(),
            leases[0]}};

    std::uint64_t retries{};
    auto result = measure(count, [&](std::uint64_t turn) {
      clock_type::time_point deadline{};

      for (;;) {
        try {
          auto source =
              sf::cpu::dispatch(scheduler, *handle, bindings[(turn - 1) % 2],
                                {.scale = 1.0F, .bias = 1.0F});
          sf::wait_detail::sync_wait(std::move(source)).value();

          return turn;
        } catch (sf::cpu::dispatch_error error) {
          const auto now = clock_type::now();
          if (deadline == clock_type::time_point{})
            deadline = now + std::chrono::seconds{1};
          if (error != sf::cpu::dispatch_error::busy || now >= deadline)
            throw std::runtime_error(
                "registered affine dispatch did not accept work");

          ++retries;

          std::this_thread::yield();
        }
      }
    });
    result.busy_retries = retries;

    return result;
  };
  auto result =
      path == "affine-direct"
          ? measure(count, transform)
          : with_runtime(execute,
                         managed_flow ? 2 * elements * sizeof(float) : 0);
  // Both outputs reflect consecutive iterations. Validate the entire buffers
  // outside timing, including the AVX2 tail.
  std::uint64_t checksum{};

  for (std::uint32_t i = 0; i != elements; ++i) {
    const auto value = (i + seed) % 1024 + count;
    if (buffers[count % 2][i] != static_cast<float>(value) ||
        (count > 1 &&
         buffers[1 - count % 2][i] != static_cast<float>(value - 1)))
      throw std::runtime_error("affine result differs from the reference");

    checksum += value;
  }

  result.checksum = checksum;
  result.caller_trace_rows = std::move(fixture.caller_rows);
  result.runtime_trace_rows = std::move(fixture.runtime_rows);

  return result;
}

auto measure_path(std::string_view path, std::uint32_t count,
                  std::uint32_t steps, std::uint32_t seed_offset = 0,
                  bool trace = false) -> sample {
  const auto direct = [steps, seed_offset](std::uint64_t seed) noexcept {
    return kernel(seed + seed_offset, steps);
  };

  const auto no_drive = []() noexcept {};

  const auto first = steps / 2;
  const auto second = steps - first;

  if (path == "direct")
    return measure(count, direct);
  if (path == "managed-ts" || path == "managed-ves")
    return with_runtime([&](sf::runtime &runtime, auto &) {
      return path == "managed-ves"
                 ? measure_scheduler(runtime.vector_scheduler(), count, direct)
                 : measure_scheduler(runtime.task_scheduler(), count, direct);
    });
  if (path == "flow-ts" || path == "flow-ts-sender") {
    flow_fixture fixture;
    auto sample = with_runtime([&](sf::runtime &runtime, auto &) {
      struct task {
        std::uint64_t value{};
        std::uint32_t steps;
      } context{0, steps};

      const std::array nodes{sf::flow::node{flow_cpu, {}}};
      const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
          &context, +[](void *argument, sf::flow::node_id,
                        sf::flow::stage const &) noexcept {
            auto &work = *static_cast<task *>(argument);
            work.value = kernel(work.value, work.steps);
            return sf::flow::outcome::success;
          }}};

      return measure_flow(
          runtime, fixture, count, trace, path == "flow-ts-sender",
          [&](std::uint64_t seed, auto offer) {
            context.value = seed + seed_offset;

            return offer({{nodes, {}, {}, {}}, stages});
          },
          [&](std::uint64_t) { return context.value; });
    });

    sample.caller_trace_rows = std::move(fixture.caller_rows);
    sample.runtime_trace_rows = std::move(fixture.runtime_rows);

    return sample;
  }
  if (path == "inline") {
    return measure(count, [&](std::uint64_t seed) {
      return complete_value(ex::then(ex::just(seed), direct), no_drive);
    });
  }
  if (path == "dependency-chain") {
    return measure(count, [&](std::uint64_t seed) {
      auto source = ex::just(seed + seed_offset) |
                    ex::then([=](std::uint64_t value) noexcept {
                      return kernel(value, first);
                    }) |
                    ex::then([=](std::uint64_t value) noexcept {
                      return kernel(value, second);
                    });

      return complete_value(std::move(source), no_drive);
    });
  }
  if (path == "fan-in") {
    return measure(count, [&](std::uint64_t seed) {
      auto left = ex::then(
          ex::just(seed + seed_offset),
          [=](std::uint64_t value) noexcept { return kernel(value, first); });
      auto source =
          ex::when_all(std::move(left), ex::just(second)) |
          ex::then([](std::uint64_t value, std::uint32_t remaining) noexcept {
            return kernel(value, remaining);
          });

      return complete_value(std::move(source), no_drive);
    });
  }
  if (path == "bulk") {
    return measure(count, [&](std::uint64_t seed) {
      auto source = ex::just(seed + seed_offset) |
                    ex::bulk(2, [=](int index, std::uint64_t &value) noexcept {
                      value = kernel(value, index == 0 ? first : second);
                    });

      return complete_value(std::move(source), no_drive);
    });
  }
  if (path == "caller") {
    ex::manual_execution_context context;

    return measure(count, [&](std::uint64_t seed) {
      auto source = ex::then(ex::schedule(context.get_scheduler()),
                             [=]() noexcept { return direct(seed); });

      return complete_value(std::move(source), [&] {
        if (!context.run_one())
          throw std::runtime_error("caller-driven queue did not dispatch");
      });
    });
  }
  if (path == "cancel-queued") {
    if (steps != 0)
      throw std::invalid_argument(
          "queued cancellation requires zero useful work");

    ex::manual_execution_context context;

    return measure(count, [&](std::uint64_t seed) {
      sched_flow::inplace_stop_source source;

      bool stopped = false;
      auto operation =
          ex::connect(ex::schedule(context.get_scheduler()),
                      stop_receiver{{source.get_token()}, &stopped});
      ex::start(operation);

      if (!source.request_stop() || !context.run_one() || !stopped)
        throw std::runtime_error("queued cancellation did not deliver stop");

      return seed + seed_offset;
    });
  }
  if (path == "cross-thread") {
    ex::run_loop context;
    std::jthread worker([&] { context.run(); });
    try {
      const auto result = measure(count, [&](std::uint64_t seed) {
        auto source = ex::then(ex::schedule(context.get_static_scheduler()),
                               [=]() noexcept { return direct(seed); });

        return std::get<0>(
            sched_flow::wait_detail::sync_wait(std::move(source)).value());
      });
      context.finish();

      return result;
    } catch (...) {
      context.finish();
      throw;
    }
  }

  throw std::invalid_argument("unknown execution path");
}

void calibrate(std::uint32_t target_ns, bool affine) {
  const auto logical_cpu = ::sched_getcpu();

  const std::uint32_t maximum_steps = affine ? affine_max_elements : 1U << 24;
  if (target_ns > 1'000'000 || (affine && target_ns == 0))
    throw std::invalid_argument("calibration target outside workload range");

  const auto count =
      target_ns == 0 ? 8192U
                     : std::max(32U, std::min(8192U, 8'000'000U / target_ns));
  std::uint32_t steps = target_ns == 0 ? 0 : 1;

  const auto evaluate = [&](std::uint32_t work) {
    return affine ? measure_affine("affine-direct", count, work)
                  : measure_path("direct", count, work);
  };
  auto result = evaluate(steps);

  std::uint32_t lower{};
  while (target_ns != 0 &&
         result.cpu.count() < std::int64_t{target_ns} * count &&
         steps < maximum_steps) {
    lower = steps;
    steps *= 2;
    result = evaluate(steps);
  }
  if (target_ns != 0 && result.cpu.count() > 0) {
    const auto desired = std::int64_t{target_ns} * count;
    auto distance = std::abs(result.cpu.count() - desired);

    auto upper = steps;
    for (unsigned attempt = 0;
         attempt != 10 && distance * 10 > desired && upper - lower > 1;
         ++attempt) {
      const auto trial_steps = lower + (upper - lower) / 2;

      const auto trial = evaluate(trial_steps);
      if (trial.cpu.count() < desired)
        lower = trial_steps;
      else
        upper = trial_steps;

      const auto error = std::abs(trial.cpu.count() - desired);
      if (error < distance) {
        steps = trial_steps;
        result = trial;
        distance = error;
      }
    }
  }

  std::cout << "{\"schema_version\":1,\"mode\":\"calibration\",\"target_ns\":"
            << target_ns << ",\"iterations\":" << steps << ",\"workload\":\""
            << (affine ? "affine-f32" : "scalar-recurrence") << '"'
            << ",\"sample_count\":" << count
            << ",\"logical_cpu\":" << logical_cpu
            << ",\"final_logical_cpu\":" << ::sched_getcpu()
            << ",\"cpu_ns\":" << result.cpu.count()
            << ",\"checksum\":" << result.checksum << "}\n";
}

void print_endpoint(std::string_view name,
                    std::optional<clock_type::time_point> time) {
  std::cout << ",\"" << name << "\":";
  if (time)
    std::cout << ns(time->time_since_epoch()).count();
  else
    std::cout << "null";
}

void print_identity(std::optional<dev::managed_lifecycle_identity> identity) {
  if (!identity) {
    std::cout << "\"generation\":null,\"offer_id\":null";
    return;
  }

  std::cout << "\"generation\":" << identity->generation
            << ",\"offer_id\":" << identity->offer;
}

void print_trace(sample const &result) {
  std::cout << ",\"idle_wall_ns\":" << result.idle_wall.count()
            << ",\"idle_cpu_ns\":" << result.idle_cpu.count()
            << ",\"endpoint_losses\":" << result.endpoint_losses
            << ",\"trace_losses\":[" << result.trace_losses[0] << ','
            << result.trace_losses[1] << ',' << result.trace_losses[2] << ']';
  print_endpoint("fence_observed", result.fence_observed);

  std::cout << ",\"caller_endpoints\":[";

  bool comma = false;
  for (const auto &row : result.caller_trace_rows) {
    if (std::exchange(comma, true))
      std::cout << ',';

    std::cout << '{';

    print_identity(row.identity);
    print_endpoint("offer_begin", row.offer_begin);
    print_endpoint("api_return", row.api_return);
    print_endpoint("consumer_enter", row.consumer_enter);
    print_endpoint("result_published", row.result_published);
    print_endpoint("caller_done", row.caller_done);

    std::cout << '}';
  }

  std::cout << "],\"runtime_endpoints\":[";

  constexpr std::array phases{"handoff",
                              "report_capture_begin",
                              "report_capture_end",
                              "slot_released",
                              "delivery_enter",
                              "delivery_return",
                              "runtime_tail_complete"};

  static_assert(phases.size() == phase_count);

  comma = false;
  for (const auto &row : result.runtime_trace_rows) {
    if (std::exchange(comma, true))
      std::cout << ',';

    std::cout << '{';

    print_identity(row.identity);

    for (std::size_t i = 0; i != phases.size(); ++i)
      print_endpoint(phases[i], row.points[i]);

    std::cout << '}';
  }

  std::cout << "],\"flow_trace_ns\":[";

  // The legacy CPU ring can fill during a single VES offer. The managed
  // endpoint ledger uses its own storage and the I/O handoff identity.
  const auto cpu = static_cast<std::size_t>(sf::runtime_trace_lane::cpu);

  comma = false;
  for (const auto &row : result.caller_trace_rows) {
    if (std::exchange(comma, true))
      std::cout << ',';

    if (!result.trace_losses[cpu] && row.end_to_terminal && row.turn_to_handoff)
      std::cout << '[' << row.end_to_terminal->count() << ','
                << row.turn_to_handoff->count() << ']';
    else
      std::cout << "null";
  }

  std::cout << ']';
}
} // namespace

int main(int argc, char **argv) {
  try {
    const auto logical_cpu = ::sched_getcpu();

    if (argc == 3) {
      const auto mode = std::string_view(argv[1]);
      if (mode == "calibrate" || mode == "calibrate-affine") {
        calibrate(number(argv[2]), mode == "calibrate-affine");
        return 0;
      }
    }
    if (argc < 4)
      throw std::invalid_argument("usage: lifecycle calibrate TARGET_NS or "
                                  "lifecycle PATH COUNT ITERATIONS [--seed N] "
                                  "[--trace]");

    const auto path = std::string_view(argv[1]);
    const auto count = number(argv[2]);
    const auto steps = number(argv[3]);

    bool trace = false;

    std::optional<std::uint32_t> seed_option;

    for (int i = 4; i < argc; ++i) {
      const auto option = std::string_view(argv[i]);
      if (option == "--trace" && !trace)
        trace = true;
      else if (option == "--seed" && !seed_option && i + 1 < argc)
        seed_option = number(argv[++i]);
      else
        throw std::invalid_argument("invalid lifecycle option");
    }

    const auto seed = seed_option.value_or(0);

    const bool affine_flow = path == "flow-ves" || path == "flow-ves-sender";

    const bool flow =
        affine_flow || path == "flow-ts" || path == "flow-ts-sender";
    if (trace && flow && count > 1024)
      throw std::invalid_argument("managed trace supports at most 1024 flows");
    if (count == 0 || count > 10'000'000 || steps > (1U << 24) ||
        std::uint64_t{count} * steps > (1ULL << 32))
      throw std::invalid_argument("workload exceeds execution bounds");

    const bool affine = path == "affine-direct" || path == "affine-ts" ||
                        path == "affine-ves" || affine_flow;

    const auto result = affine ? measure_affine(path, count, steps, seed, trace)
                               : measure_path(path, count, steps, seed, trace);
    if (!affine) {
      const auto expected = batch(count, [=](std::uint64_t index) {
        return kernel(index + seed, steps);
      });
      if (result.checksum != expected)
        throw std::runtime_error("work checksum differs from reference");
    }

    const bool sender = path.ends_with("-sender");

    std::cout << "{\"schema_version\":2,\"completion_contract_version\":2"
              << ",\"mode\":\"" << (trace ? "diagnostic" : "measurement") << '"'
              << ",\"batch_boundary\":\""
              << (flow ? "runtime-tail-confirmed" : "caller-done") << '"'
              << ",\"pacing\":\""
              << (flow ? "depth-one-notification" : "sequential-caller") << '"'
              << ",\"instrumentation\":\""
              << (flow ? (trace ? "tail-counter-and-endpoints" : "tail-counter")
                       : "none")
              << '"' << ",\"result_ownership\":\""
              << (flow ? (sender ? "owning-report" : "borrowed-spans")
                       : "path-result")
              << '"' << ",\"path\":\"" << path << "\",\"completed_operations\":"
              << (path == "cancel-queued" ? 0 : count)
              << ",\"stopped_operations\":"
              << (path == "cancel-queued" ? count : 0)
              << ",\"iterations\":" << steps << ",\"workload\":\""
              << (affine ? "affine-f32" : "scalar-recurrence") << '"'
              << ",\"seed\":" << seed << ",\"wall_ns\":" << result.wall.count()
              << ",\"process_cpu_ns\":" << result.cpu.count()
              << ",\"logical_cpu\":" << logical_cpu
              << ",\"final_logical_cpu\":" << ::sched_getcpu()
              << ",\"busy_retries\":" << result.busy_retries;
    if (flow)
      std::cout << ",\"full_retries\":" << result.full_retries
                << ",\"offered\":" << result.offered
                << ",\"accepted\":" << result.accepted
                << ",\"delivered\":" << result.delivered
                << ",\"confirmed_runtime_tails\":" << result.confirmed_tails
                << ",\"runtime_generation\":" << result.generation
                << ",\"complete_wall_ns\":" << result.complete_wall.count()
                << ",\"complete_process_cpu_ns\":"
                << result.complete_cpu.count()
                << ",\"shutdown_ns\":" << result.shutdown.count();
    if (trace && flow)
      print_trace(result);

    std::cout << ",\"checksum\":" << result.checksum << "}\n";
  } catch (unsupported const &error) {
    std::cerr << error.what() << '\n';
    return 77;
  } catch (std::exception const &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
