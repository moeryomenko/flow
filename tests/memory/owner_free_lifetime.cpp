#include "../../src/memory/worker_heap.hpp"

#include <boost/ut.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <semaphore>
#include <thread>

namespace memory = sched_flow::memory;
namespace detail = memory::detail;
namespace vm = memory::linux_vm;
using namespace std::chrono_literals;

thread_local unsigned check_count{};

void check(bool value, const char *description) {
  ++check_count;
  if (!value) {
    std::fprintf(stderr, "%s\n", description);
    std::abort();
  }
}

struct pause_at_admission {
  pthread_mutex_t *mutex{};
  std::binary_semaphore reached{0}, resume{0};
};

thread_local pthread_mutex_t **capture_mutex{};
thread_local pause_at_admission *pause_target{};

void before_mutex_lock(pthread_mutex_t *mutex) {
  if (capture_mutex && !*capture_mutex) {
    *capture_mutex = mutex;
  }

  if (pause_target && mutex == pause_target->mutex) {
    auto *pause = pause_target;
    pause_target = nullptr;

    pause->reached.release();
    check(pause->resume.try_acquire_for(10s), "owner resume watchdog");
  }
}

extern "C" int __real_pthread_mutex_lock(pthread_mutex_t *);
extern "C" int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex) {
  before_mutex_lock(mutex);

  return __real_pthread_mutex_lock(mutex);
}

#ifdef _LIBCPP_VERSION
// libc++ locks pthread mutexes inside its shared library.
extern "C" void __real__ZNSt3__15mutex4lockEv(std::mutex *);
extern "C" void __wrap__ZNSt3__15mutex4lockEv(std::mutex *mutex) {
  before_mutex_lock(mutex->native_handle());
  __real__ZNSt3__15mutex4lockEv(mutex);
}
#endif

pthread_mutex_t *credit_mutex(detail::adaptive_credit_domain &domain,
                              detail::credit_owner_id id) {
  pthread_mutex_t *mutex{};
  capture_mutex = &mutex;

  const auto status = domain.snapshot(id);

  capture_mutex = nullptr;

  check(status.has_value() && mutex, "locate adaptive credit mutex");

  return mutex;
}

void wait(std::binary_semaphore &signal) {
  check(signal.try_acquire_for(10s), "controller watchdog");
}

struct heap_fixture {
  static constexpr std::size_t slab_size = 16384;
  vm::reservation backing = vm::reservation::reserve(65536, 65536).value();
  std::array<detail::slab_directory::entry, 4> directory_entries{};
  std::array<detail::worker_slab, 1> records{};
  detail::slab_directory directory{backing.range().data(), directory_entries};
  std::shared_ptr<detail::adaptive_credit_domain> domain =
      std::make_shared<detail::adaptive_credit_domain>(1, 0);
  detail::credit_owner_id id = domain->attach(0).value();
  detail::worker_heap_control control{backing, directory, records};
  int owner{}, successor{};

  heap_fixture() { control.enable_adaptive(domain, id); }
};

void live_pending_detached_guard_reuse() {
  heap_fixture fixture;

  pause_at_admission pause{credit_mutex(*fixture.domain, fixture.id)};

  std::binary_semaphore allocated{0}, start_collect{0}, collected{0};

  std::binary_semaphore guarded_reclaim{0}, guard_rejected{0}, retry{0};

  void *remote{};
  unsigned owner_checks{};
  std::thread owner([&] {
    detail::worker_heap heap(fixture.control, &fixture.owner);
    auto *local = heap.allocate(32, 16);
    remote = heap.allocate(32, 16);
    check(local && remote && fixture.records[0].outstanding == 2,
          "two live blocks");

    check(heap.reclaim_backing(1) == 0, "live blocks keep backing");
    heap.deallocate(local);

    check(fixture.records[0].outstanding == 1, "owner free decremented once");

    allocated.release();

    wait(start_collect);

    check(heap.reclaim_backing(1) == 0, "pending block keeps backing");

    pause_target = &pause;
    check(heap.collect_remote(1, 1) == 1 && !pause_target,
          "one detached return collected");

    check(fixture.records[0].outstanding == 0,
          "owner accounted detached block");

    collected.release();

    wait(guarded_reclaim);

    check(heap.reclaim_backing(1) == 0, "held directory guard blocks erase");

    guard_rejected.release();

    wait(retry);

    check(heap.reclaim_backing(1) == heap_fixture::slab_size,
          "guard release permits erase");

    check(!fixture.directory.lookup(remote).get() &&
              fixture.control.pending().pending_bytes == 0 &&
              fixture.control.pending().withheld_bytes == 0,
          "directory and backlog drained");

    auto *reused = heap.allocate(32, 16);
    check(reused == local, "same slab address reused");
    heap.deallocate(reused);
    owner_checks = check_count;
  });
  wait(allocated);

  detail::worker_heap::deallocate_remote(fixture.directory, remote);
  check(fixture.control.pending().pending_bytes == 32,
        "remote return published");
  {
    auto guard = fixture.directory.lookup(remote);
    check(guard.get() == &fixture.records[0], "record guarded");

    start_collect.release();

    wait(pause.reached);

    check(fixture.records[0].outstanding == 1 &&
              !fixture.records[0].remote_pending &&
              fixture.control.pending().pending_bytes == 32 &&
              !fixture.control.try_reclaim(),
          "detached batch remains outstanding");

    pause.resume.release();

    wait(collected);

    guarded_reclaim.release();

    wait(guard_rejected);
  }

  retry.release();

  owner.join();
  boost::ut::expect(owner_checks > 0);

  std::puts("live, pending and detached blocks defer reclamation");
}

void live_handoff() {
  heap_fixture fixture;

  detail::worker_heap original(fixture.control, &fixture.owner);
  auto *first = static_cast<char *>(original.allocate(32, 16));
  auto *second = static_cast<char *>(original.allocate(32, 16));
  check(first && second, "two allocations to hand off");
  first[0] = 17;
  second[0] = 29;

  original.retire();

  fixture.domain->set_budget(64);
  check(fixture.domain->grow(fixture.id, 64),
        "admit both returned live blocks");

  std::binary_semaphore first_freed{0}, remote_ready{0};
  unsigned successor_checks{};
  std::thread thread([&] {
    detail::worker_heap successor(fixture.control, &fixture.successor);
    check(successor && fixture.records[0].owner == &fixture.successor &&
              fixture.records[0].outstanding == 2 && first[0] == 17 &&
              second[0] == 29,
          "successor sees both live payloads and adopts directory ownership");
    successor.deallocate(first);

    check(fixture.records[0].outstanding == 1 &&
              fixture.control.pending().pending_bytes == 0,
          "successor direct return");

    first_freed.release();

    wait(remote_ready);

    check(successor.collect_remote(2, 1) == 1 &&
              successor.collect_remote(2, 1) == 0,
          "former owner caused exactly one remote return");

    check(fixture.records[0].outstanding == 0 &&
              fixture.control.pending().pending_bytes == 0 &&
              fixture.control.pending().withheld_bytes == 0,
          "handoff drained");
    successor_checks = check_count;
  });
  wait(first_freed);

  detail::worker_heap::deallocate_remote(fixture.directory, second);
  check(fixture.control.pending().pending_bytes == 32,
        "former owner publishes second return");

  remote_ready.release();

  thread.join();
  boost::ut::expect(successor_checks > 0);
}

int main(int argc, const char **argv) {
  using namespace boost::ut;
  [[maybe_unused]] suite lifetime = [] {
    "owner free/live pending detached and reuse"_test = [] {
      check_count = 0;
      live_pending_detached_guard_reuse();
      expect(check_count > 0);
    };

    "owner free/live handoff"_test = [] {
      check_count = 0;
      live_handoff();
      expect(check_count > 0);
      std::puts("successor and former owner returns verified");
    };
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
