#include <flow/memory.hpp>

#include <boost/ut.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>
#include <thread>

namespace {
namespace mem = sched_flow::memory;
using namespace std::chrono_literals;

template <class T>
void check(T const &condition, std::source_location const source =
                                   std::source_location::current()) {
  if (!static_cast<bool>(condition)) {
    std::fprintf(stderr, "%s:%u: check failed\n", source.file_name(),
                 source.line());
    std::abort();
  }
}

template <class T>
void verify(T const &condition, std::source_location const source =
                                    std::source_location::current()) {
  boost::ut::expect(static_cast<bool>(condition));
  check(condition, source);
}

struct backing {
  alignas(64) std::array<std::byte, 128> bytes{};
  std::atomic<int> releases{0};
  std::thread::id released_by{};
  mem::arena_stage fail{mem::arena_stage::none};
  bool short_mapping{};
  bool mapped{};
  int steps{};
};

auto map(void *context, std::size_t bytes) noexcept
    -> std::expected<std::span<std::byte>, int> {
  auto &storage = *static_cast<backing *>(context);
  if (storage.fail == mem::arena_stage::mapping) {
    return std::unexpected(7);
  }
  check(!storage.mapped && bytes <= storage.bytes.size());
  storage.mapped = true;

  return std::span{storage.bytes}.first(bytes -
                                        (storage.short_mapping ? 1 : 0));
}

auto prepare_step(void *context, std::span<std::byte> bytes,
                  mem::arena_stage stage,
                  mem::arena_descriptor const &) noexcept
    -> mem::arena_step_result {
  auto &storage = *static_cast<backing *>(context);
  check(storage.mapped && bytes.data() == storage.bytes.data());
  ++storage.steps;
  bytes[0] = std::byte{42}; // Simulate partial progress even on failure.
  return stage == storage.fail
             ? mem::arena_step_result{mem::arena_step_status::failed, 17}
             : mem::arena_step_result{mem::arena_step_status::applied};
}

void unmap(void *context, std::span<std::byte> bytes) noexcept {
  auto &storage = *static_cast<backing *>(context);
  check(storage.mapped && bytes.data() == storage.bytes.data());
  storage.mapped = false;
  storage.released_by = std::this_thread::get_id();
  storage.releases.fetch_add(1, std::memory_order_relaxed);
}

void partial_setup_and_retry() {
  mem::root_account root;
  verify(root.configure(128, 16, 1));
  mem::arena pool(root);
  mem::reclamation_domain domain;
  backing storage;
  mem::arena_backend const backend{&storage, 64, map, prepare_step, unmap};
  mem::arena_descriptor options{
      .bytes = 31,
      .alignment = 32,
      .population = mem::arena_population::write,
      .huge_pages = mem::arena_huge_pages::prefer_transparent,
      .lock_pages = true,
  };
  verify(domain.start({.capacity = 64, .max_arenas = 1}));
  verify(pool.requirements(options, &backend)->bytes == 64);
  auto overflow = options;
  overflow.bytes = std::numeric_limits<std::size_t>::max();
  verify(pool.requirements(overflow, &backend).error() ==
         mem::memory_error::overflow);

  int expected_steps = 0;
  int expected_releases = 0;

  for (auto stage : {mem::arena_stage::mapping, mem::arena_stage::huge_pages,
                     mem::arena_stage::population, mem::arena_stage::locking}) {
    storage.fail = stage;
    storage.steps = 0;
    auto failure = domain.prepare(pool, options, backend);
    verify(!failure && failure.error().stage == stage &&
           failure.error().native_status == (expected_steps == 0 ? 7 : 17));
    verify(storage.steps == expected_steps && !storage.mapped &&
           storage.releases.load() == expected_releases);
    verify(pool.state() == mem::arena_state::failed && domain.used() == 0);
    verify(!pool.try_reserve(1));
    ++expected_steps;
    ++expected_releases;
  }

  storage.short_mapping = true;
  auto short_mapping = domain.prepare(pool, options, backend);
  verify(!short_mapping &&
         short_mapping.error().stage == mem::arena_stage::mapping &&
         short_mapping.error().cause == mem::memory_error::invalid_request &&
         storage.releases.load() == expected_releases && domain.used() == 0);
  storage.short_mapping = false;
  options.strict = false;
  storage.fail = mem::arena_stage::population;
  auto ready = domain.prepare(pool, options, backend);
  verify(ready && ready->generation == 1 && domain.used() == 64);
  verify(ready->population.status == mem::arena_step_status::failed &&
         ready->population.native_status == 17 &&
         ready->locking.status == mem::arena_step_status::applied);
  auto pending = pool.try_reserve(ready->generation);
  verify(pending && root.try_usage()->reserved == 64);
  auto held = pending->materialize();
  verify(held.bytes().size() == 31 && held.capacity() == 64 &&
         held.bytes()[0] == std::byte{42});
  verify(pool.detach_returns());
  verify(!pool.try_reserve(ready->generation) && domain.reclaim() == 0);
  held.reset();
  verify(storage.mapped && domain.used() == 64);
  verify(domain.reclaim() == 1 && !storage.mapped && domain.used() == 0 &&
         pool.state() == mem::arena_state::released);
  verify(domain.finish());
}

void caller_backing_validation() {
  mem::root_account root;
  verify(root.configure(128, 16, 1));
  mem::arena first(root);
  mem::arena second(root);
  mem::reclamation_domain domain;
  alignas(64) std::array<std::byte, 128> bytes{};
  auto span = std::span<std::byte>{bytes};
  verify(domain.start({.capacity = 128, .max_arenas = 2}));
  mem::arena_descriptor const options{.bytes = 33, .alignment = 64};
  verify(domain.prepare(first, options, span.first(63)).error().cause ==
         mem::memory_error::short_backing);
  verify(domain.prepare(first, options, span.subspan(1)).error().cause ==
         mem::memory_error::misaligned_backing);
  auto strict = options;
  strict.population = mem::arena_population::write;
  auto unsupported = domain.prepare(first, strict, span);
  verify(!unsupported &&
         unsupported.error().stage == mem::arena_stage::population &&
         unsupported.error().cause == mem::memory_error::unsupported &&
         domain.used() == 0);
  auto ready = domain.prepare(first, options, span);
  verify(ready && domain.used() == 64);
  auto const too_large =
      domain.prepare(second, {.bytes = 65, .alignment = 64}, span);
  verify(!too_large &&
         too_large.error().cause == mem::memory_error::capacity_exhausted &&
         second.state() == mem::arena_state::reserved && domain.used() == 64);
  verify(domain.prepare(second, options, span).error().cause ==
         mem::memory_error::overlapping_backing);
  verify(domain.prepare(second, options, span.last(64)));
  verify(!domain.finish());
  auto pending = first.try_reserve(ready->generation);
  verify(pending);
  verify(root.try_set_cap(64));
  verify(second.try_reserve(1).error() ==
         mem::memory_error::capacity_exhausted);
  verify(domain.used() == 128 && root.try_usage()->reserved == 64);
  verify(first.detach_returns() && second.detach_returns());
  verify(domain.reclaim() == 1);
  pending->reset();
  verify(domain.reclaim() == 1);
  auto next = domain.prepare(first, options, span);
  verify(next && next->generation != ready->generation);
  verify(!first.try_reserve(ready->generation));
  verify(first.detach_returns() && domain.reclaim() == 1 && domain.finish());
}

struct online_agent {
  std::atomic<int> calls{0};
  std::atomic<bool> entered{false};
  std::atomic<bool> proceed{false};
};

// Hold this publisher tail open to make the shutdown race deterministic.
void signal(void *context) noexcept {
  auto &agent = *static_cast<online_agent *>(context);
  agent.calls.fetch_add(1, std::memory_order_relaxed);
  agent.entered.store(true, std::memory_order_release);
  agent.entered.notify_one();
  agent.proceed.wait(false, std::memory_order_acquire);
}

void return_detachment_and_late_import() {
  mem::root_account root;
  mem::root_account foreign;
  verify(root.configure(128, 16, 1) && foreign.configure(64, 16, 1));
  mem::arena first(root);
  mem::arena second(root);
  mem::unit_slot imported(foreign);
  mem::reclamation_domain domain;
  backing first_storage;
  backing second_storage;
  mem::arena_backend const first_backend{&first_storage, 64, map, prepare_step,
                                         unmap};
  mem::arena_backend const second_backend{&second_storage, 64, map,
                                          prepare_step, unmap};
  verify(domain.start({.capacity = 128, .max_arenas = 2}));
  mem::lease late;
  {
    online_agent agent;
    auto a =
        domain.prepare(first, {.bytes = 16}, first_backend, {&agent, signal});
    auto b =
        domain.prepare(second, {.bytes = 16}, second_backend, {&agent, signal});
    verify(a && b);
    auto first_pending = first.try_reserve(a->generation);
    auto second_pending = second.try_reserve(b->generation);
    verify(first_pending && second_pending);
    auto first_result = first_pending->materialize();
    auto second_result = second_pending->materialize();
    auto imported_result = foreign.try_import(imported, second_result);
    verify(imported_result);
    late = std::move(*imported_result);
    second_result.reset();
    std::jthread worker([&] { first_result.reset(); });
    agent.entered.wait(false, std::memory_order_acquire);
    auto reused = first.try_reserve(a->generation);
    verify(reused); // The online notification follows publication of idle.
    verify(!first.detach_returns() && second.detach_returns());
    verify(domain.reclaim() == 0 && agent.calls.load() == 1);
    reused->reset(); // Offline even while the old online tail is still live.
    verify(agent.calls.load() == 1);
    agent.proceed.store(true, std::memory_order_release);
    agent.proceed.notify_one();
    worker.join();
    verify(first.detach_returns() && domain.reclaim() == 1);
  }
  verify(late.writable_bytes() && root.try_usage()->retained == 64);
  late.reset();
  verify(root.try_usage()->retained == 0 &&
         foreign.try_usage()->retained == 0 && second_storage.mapped);
  verify(domain.reclaim() == 1 && !second_storage.mapped && domain.finish());
}

void independent_service() {
  mem::root_account root;
  verify(root.configure(64, 16, 1));
  mem::arena pool(root);
  mem::reclamation_domain domain;
  backing storage;
  mem::arena_backend const backend{&storage, 64, map, prepare_step, unmap};
  auto started =
      domain.start({.capacity = 64,
                    .max_arenas = 1,
                    .policy = mem::reclamation_policy::independent_service,
                    .poll_interval = 1ms});
  if (!mem::reclamation_domain::service_supported()) {
    verify(!started && started.error().cause == mem::memory_error::unsupported);
    return;
  }
  verify(started);
  auto ready = domain.prepare(pool, {.bytes = 32}, backend);
  verify(ready);
  auto pending = pool.try_reserve(ready->generation);
  verify(pending);
  auto held = pending->materialize();
  verify(pool.detach_returns() && !domain.finish());
  held.reset();
  auto const deadline = std::chrono::steady_clock::now() + 3s;

  while (pool.state() != mem::arena_state::released) {
    verify(std::chrono::steady_clock::now() < deadline);
    std::this_thread::sleep_for(1ms);
  }
  verify(domain.used() == 0 && storage.releases.load() == 1 &&
         storage.released_by != std::this_thread::get_id() && domain.finish());
}

void native_preparation() {
  auto native = mem::native_arena_backend();
  if (!native) {
    verify(native.error().cause == mem::memory_error::unsupported);
    return;
  }
  mem::root_account root;
  verify(root.configure(native->granularity, 1, 1));
  mem::arena pool(root);
  mem::reclamation_domain domain;
  verify(domain.start({.capacity = native->granularity, .max_arenas = 1}));
  auto ready =
      domain.prepare(pool,
                     {.bytes = 17,
                      .alignment = 16,
                      .population = mem::arena_population::write,
                      .huge_pages = mem::arena_huge_pages::avoid_transparent,
                      .strict = false},
                     *native);
  verify(ready && domain.used() == native->granularity);
  auto pending = pool.try_reserve(ready->generation);
  verify(pending);
  auto held = pending->materialize();
  verify(held.bytes()[0] == std::byte{0});
  (*held.writable_bytes())[0] = std::byte{33};
  verify(pool.detach_returns() && domain.reclaim() == 0);
  held.reset();
  verify(domain.reclaim() == 1 && domain.finish());
}
} // namespace

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite arenas = [] {
    "arena/partial setup and retry"_test = partial_setup_and_retry;

    "arena/caller backing validation"_test = caller_backing_validation;

    "arena/detachment and late import"_test = return_detachment_and_late_import;

    "arena/independent service"_test = independent_service;

    "arena/native preparation"_test = native_preparation;
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
