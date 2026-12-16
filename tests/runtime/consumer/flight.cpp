#include "managed_lifecycle_probe.hpp"

#include <sched-flow/ext/scope.hpp>
#include <sched-flow/runtime.hpp>
#include <sched-flow/static-connect.hpp>

#include <fcntl.h>
#include <linux/io_uring.h>
#include <linux/perf_event.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numeric>
#include <optional>
#include <semaphore>
#include <source_location>
#include <thread>
#include <utility>

namespace sf = sched_flow;
namespace ex = sf::native_detail;
using namespace std::chrono_literals;

namespace {
std::atomic<unsigned> allocations{};
std::atomic<unsigned> starts{};
std::atomic<unsigned> joins{};
struct observation_pause {
  std::atomic<bool> entered{};
  std::atomic<bool> resume{};
  unsigned mutex_attempts{};
};
thread_local observation_pause *pause_snapshot{};
std::atomic<std::int64_t> prefetch_clock_shift{};
std::atomic<bool> inject_probe_service{};
std::atomic<bool> cross_handoff_boundary{};
std::atomic<unsigned> prefetch_calls{};
std::atomic<unsigned> demand_calls{};
constexpr std::array retry_status{-EINTR, -EAGAIN, -EBUSY,
                                  -EINTR, -EAGAIN, -EBUSY};
struct handoff_boundary {
  bool timeout;
  std::byte const *vector_end{};
  std::atomic<bool> entered{};
  std::atomic<bool> delivered{};
  std::binary_semaphore run_task{0};
  std::binary_semaphore published{0};
  std::binary_semaphore release_tail{0};
  std::binary_semaphore terminal{0};
  unsigned progress_retries{}, wait_retries{};
  bool crossed{};
};
std::atomic<handoff_boundary *> handoff{};
thread_local handoff_boundary *handoff_producer{};
} // namespace

struct io_uring;
struct io_uring_cqe;
struct __kernel_timespec;
thread_local handoff_boundary *handoff_owner{};
// Correctness-only stimulus on the existing I/O owner, not a measurement.
thread_local std::optional<std::chrono::steady_clock::time_point>
    io_progress_ring_hold{};
struct io_progress_cqe_crossing {
  void *context{};
  void (*cross)(void *) noexcept {};
};
thread_local io_progress_cqe_crossing io_progress_cqe_hook{};

extern "C" {
int __real_io_uring_get_events(io_uring *);
unsigned __real_io_uring_peek_batch_cqe(io_uring *, io_uring_cqe **, unsigned);
int __real_io_uring_wait_cqe_timeout(io_uring *, io_uring_cqe **,
                                     __kernel_timespec *);
int __real_nanosleep(timespec const *, timespec *);

unsigned __wrap_io_uring_peek_batch_cqe(io_uring *ring, io_uring_cqe **entries,
                                        unsigned count) {
  const auto found = __real_io_uring_peek_batch_cqe(ring, entries, count);
  // Match a real positive native transfer result, not the notifier or a
  // close result. The native identity namespace uses the high bit.
  constexpr auto native_identity = std::uint64_t{1} << 63U;
  if (found && io_progress_cqe_hook.cross &&
      (entries[0]->user_data & native_identity) && entries[0]->res > 0) {
    auto hook = std::exchange(io_progress_cqe_hook, io_progress_cqe_crossing{});
    hook.cross(hook.context);
  }
  return found;
}

int __wrap_io_uring_get_events(io_uring *ring) {
  if (const auto until = std::exchange(io_progress_ring_hold, std::nullopt))
    while (std::chrono::steady_clock::now() < *until)
      std::this_thread::sleep_until(*until);

  if (auto *probe = handoff.load();
      probe && probe->entered.load() &&
      probe->progress_retries < retry_status.size()) {
    handoff_owner = probe;
    return retry_status[probe->progress_retries++];
  }
  return __real_io_uring_get_events(ring);
}

int __wrap_io_uring_wait_cqe_timeout(io_uring *ring, io_uring_cqe **cqe,
                                     __kernel_timespec *timeout) {
  if (auto *probe = handoff.load();
      probe && probe->entered.load() && !probe->crossed) {
    handoff_owner = probe;
    if (probe->wait_retries < retry_status.size())
      return retry_status[probe->wait_retries++];

    // The ring has completed its last park check. Publish while the worker
    // and owner are on opposite sides of the actual native wait.
    probe->crossed = true;
    probe->run_task.release();
    if (!probe->published.try_acquire_for(5s))
      std::abort();
    if (probe->timeout)
      return -ETIME;
    const auto result = __real_io_uring_wait_cqe_timeout(ring, cqe, timeout);
    if (result != 0)
      std::abort();
    return result;
  }
  return __real_io_uring_wait_cqe_timeout(ring, cqe, timeout);
}

int __wrap_nanosleep(timespec const *time, timespec *rest) {
  // Only the owner selected by the native wait fixture is observed here.
  if (handoff_owner && !handoff_owner->delivered.load())
    std::abort();
  return __real_nanosleep(time, rest);
}
}

#define WAKE_IO "_ZN10sched_flow14runtime_detail5state7wake_ioEv"
void actual_wake_io(void *) noexcept asm("__real_" WAKE_IO);
void wrapped_wake_io(void *) noexcept asm("__wrap_" WAKE_IO);
#undef WAKE_IO
thread_local std::binary_semaphore *early_delivery{};
void wrapped_wake_io(void *state) noexcept {
  actual_wake_io(state);
  if (auto *gate = std::exchange(early_delivery, nullptr))
    if (!gate->try_acquire_for(5s))
      std::abort();
  if (auto *probe = std::exchange(handoff_producer, nullptr)) {
    probe->published.release();
    if (!probe->release_tail.try_acquire_for(5s))
      std::abort();
  }
}

void cross_completion_boundary(handoff_boundary &probe) noexcept {
  if (!probe.entered.exchange(true)) {
    if (!probe.run_task.try_acquire_for(5s))
      std::abort();
    handoff_producer = &probe;
  }
}

#define AFFINE_AVX2_SYMBOL                                                     \
  "_ZN10sched_flow3cpu7kernels11affine_avx2ESt4spanIKSt4byteLm184467440737095" \
  "51615EES2_IS3_Lm18446744073709551615EENS0_16dispatch_optionsENS0_10store_"  \
  "modeE"
using affine_input = std::span<std::byte const>;
using affine_output = std::span<std::byte>;
void actual_affine(affine_input, affine_output, sf::cpu::dispatch_options,
                   sf::cpu::store_mode) noexcept
    asm("__real_" AFFINE_AVX2_SYMBOL);
void wrapped_affine(affine_input, affine_output, sf::cpu::dispatch_options,
                    sf::cpu::store_mode) noexcept
    asm("__wrap_" AFFINE_AVX2_SYMBOL);
#undef AFFINE_AVX2_SYMBOL
void wrapped_affine(affine_input input, affine_output output,
                    sf::cpu::dispatch_options options,
                    sf::cpu::store_mode stores) noexcept {
  if (auto *probe = handoff.load();
      probe && probe->vector_end == output.data() + output.size())
    cross_completion_boundary(*probe);
  actual_affine(input, output, options, stores);
}

auto actual_steady_now() noexcept -> std::chrono::steady_clock::time_point
    asm("__real__ZNSt6chrono3_V212steady_clock3nowEv");
auto wrapped_steady_now() noexcept -> std::chrono::steady_clock::time_point
    asm("__wrap__ZNSt6chrono3_V212steady_clock3nowEv");
auto wrapped_steady_now() noexcept -> std::chrono::steady_clock::time_point {
  if (pause_snapshot) {
    pause_snapshot->entered.store(true, std::memory_order_release);
    pause_snapshot->entered.notify_one();
    pause_snapshot->resume.wait(false, std::memory_order_acquire);
  }
  return actual_steady_now() +
         std::chrono::nanoseconds{prefetch_clock_shift.load()};
}

// Emulate an owner preemption immediately before capturing the handoff.
#define FLOW_DELIVER                                                           \
  "_ZNK10sched_flow14runtime_detail16flow_observation7deliverEv"
using delivery_stamp = std::chrono::steady_clock::time_point;
auto actual_flow_deliver(void const *) noexcept -> delivery_stamp
    asm("__real_" FLOW_DELIVER);
auto wrapped_flow_deliver(void const *) noexcept -> delivery_stamp
    asm("__wrap_" FLOW_DELIVER);
#undef FLOW_DELIVER
auto wrapped_flow_deliver(void const *observation) noexcept -> delivery_stamp {
  if (cross_handoff_boundary.exchange(false))
    prefetch_clock_shift.fetch_add(std::chrono::nanoseconds{1s}.count());
  return actual_flow_deliver(observation);
}

// Correctness stimulus: run the real kernel, but extend its measured service
// interval on demand. These CTest processes are not benchmark results.
#define PROBE_AVX2_SYMBOL                                                      \
  "_ZN10sched_flow3cpu7kernels10probe_"                                        \
  "avx2ESt4spanIKSt4byteLm18446744073709551615EERNS0_6detail11kernel_"         \
  "work11probe_stateEhb"
using probe_state = sf::cpu::detail::kernel_work::probe_state;
bool actual_probe(std::span<std::byte const>, probe_state &, std::uint8_t,
                  bool) noexcept asm("__real_" PROBE_AVX2_SYMBOL);
bool wrapped_probe(std::span<std::byte const>, probe_state &, std::uint8_t,
                   bool) noexcept asm("__wrap_" PROBE_AVX2_SYMBOL);
#undef PROBE_AVX2_SYMBOL
bool wrapped_probe(std::span<std::byte const> input, probe_state &state,
                   std::uint8_t rounds, bool prefetch) noexcept {
  ++(prefetch ? prefetch_calls : demand_calls);
  if (inject_probe_service.load())
    prefetch_clock_shift.fetch_add(std::chrono::nanoseconds{2ms}.count());
  return actual_probe(input, state, rounds, prefetch);
}

int actual_mutex_trylock(pthread_mutex_t *) asm("__real_pthread_mutex_trylock");
int wrapped_mutex_trylock(pthread_mutex_t *) asm(
    "__wrap_pthread_mutex_trylock");
int wrapped_mutex_trylock(pthread_mutex_t *mutex) {
  if (pause_snapshot)
    ++pause_snapshot->mutex_attempts;
  return actual_mutex_trylock(mutex);
}

extern "C" {
void *__real_malloc(std::size_t);
void *__wrap_malloc(std::size_t n) {
  ++allocations;
  return __real_malloc(n);
}
void *__real_calloc(std::size_t, std::size_t);
void *__wrap_calloc(std::size_t n, std::size_t bytes) {
  ++allocations;
  return __real_calloc(n, bytes);
}
void *__real_realloc(void *, std::size_t);
void *__wrap_realloc(void *ptr, std::size_t n) {
  ++allocations;
  return __real_realloc(ptr, n);
}
void *__real__Znwm(std::size_t);
void *__wrap__Znwm(std::size_t n) {
  ++allocations;
  return __real__Znwm(n);
}
void *__real__Znam(std::size_t);
void *__wrap__Znam(std::size_t n) {
  ++allocations;
  return __real__Znam(n);
}
void *__real__ZnwmSt11align_val_t(std::size_t, std::align_val_t);
void *__wrap__ZnwmSt11align_val_t(std::size_t n, std::align_val_t alignment) {
  ++allocations;
  return __real__ZnwmSt11align_val_t(n, alignment);
}
void *__real__ZnamSt11align_val_t(std::size_t, std::align_val_t);
void *__wrap__ZnamSt11align_val_t(std::size_t n, std::align_val_t alignment) {
  ++allocations;
  return __real__ZnamSt11align_val_t(n, alignment);
}
int __real_pthread_create(pthread_t *, pthread_attr_t const *,
                          void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *thread, pthread_attr_t const *attr,
                          void *(*entry)(void *), void *context) {
  const auto status = __real_pthread_create(thread, attr, entry, context);
  if (!status)
    ++starts;
  return status;
}
int __real_pthread_join(pthread_t, void **);
int __wrap_pthread_join(pthread_t thread, void **result) {
  const auto status = __real_pthread_join(thread, result);
  if (!status)
    ++joins;
  return status;
}
}

namespace {
void check(bool good, const char *message = "runtime assertion failed",
           std::source_location where = std::source_location::current()) {
  if (!good) {
    std::fprintf(stderr, "%s:%u %s\n", where.file_name(), where.line(),
                 message);
    std::abort();
  }
}

struct observations {
  sf::runtime *runtime{};
  sf::file_transform_result result{};
  std::optional<sf::file_transform_error> failure{};
  std::optional<sf::runtime_error> rejection{};
  unsigned deliveries{};
  sf::runtime_join self_join{};
  handoff_boundary *handoff{};
};

struct file_receiver {
  using receiver_concept = ex::receiver_t;
  observations *state;

  void set_value(sf::file_transform_result result) && noexcept {
    state->self_join = state->runtime->join();
    state->result = std::move(result);
    ++state->deliveries;
    if (auto *probe = state->handoff) {
      probe->delivered.store(true);
      probe->terminal.release();
    }
  }
  void set_error(sf::file_transform_error error) && noexcept {
    state->self_join = state->runtime->join();
    state->failure = std::move(error);
    ++state->deliveries;
  }
  void set_error(sf::runtime_error error) && noexcept {
    state->rejection = error;
    ++state->deliveries;
  }
};

struct wait_receiver {
  using receiver_concept = ex::receiver_t;
  int *result;
  void set_value() && noexcept { *result = 1; }
  void set_error(sf::runtime_error error) && noexcept {
    *result = error == sf::runtime_error::self_dependency ? -2 : -1;
  }
};

template <class Error> struct self_wait_receiver {
  using receiver_concept = ex::receiver_t;
  unsigned *deliveries;

  void set_value() && noexcept { check(false); }

  void set_error(Error error) && noexcept {
    check(error == sf::runtime_error::self_dependency);
    ++*deliveries;
  }
};

template <class Error> void check_self_wait(sf::runtime &runtime) noexcept {
  using sender = decltype(runtime.when_quiescent());
  using error_signature = ex::set_error_t(sf::runtime_error);
  using signatures =
      ex::completion_signatures<ex::set_value_t(), error_signature>;
  using discovered = ex::completion_signatures_of_t<sender>;
  static_assert(std::same_as<discovered, signatures>);
  static_assert(ex::receiver_of<self_wait_receiver<Error>, signatures>);

  unsigned deliveries = 0;
  auto operation = ex::connect(runtime.when_quiescent(),
                               self_wait_receiver<Error>{&deliveries});
  ex::start(operation);
  check(deliveries == 1);
}

struct schedule_receiver {
  using receiver_concept = ex::receiver_t;
  int *result;
  sf::runtime *self{};
  void set_value() && noexcept {
    if (self) {
      check(self->join() == sf::runtime_join::would_deadlock);
      using error = sf::runtime_error;
      check_self_wait<error &&>(*self);
      check_self_wait<error>(*self);
      check_self_wait<const error &>(*self);
    }
    *result = 1;
  }
  void set_stopped() && noexcept { *result = -1; }
  template <class Error> void set_error(Error) && noexcept { *result = -2; }
};

struct timer_receiver {
  using receiver_concept = ex::receiver_t;
  int *result;

  void set_value() && noexcept {
    check(*result == 0);
    *result = 1;
  }
  void set_stopped() && noexcept {
    check(*result == 0);
    *result = -1;
  }
  void set_error(sf::runtime_error) && noexcept { check(false); }
};

struct rejected_timer_receiver {
  using receiver_concept = ex::receiver_t;
  std::optional<sf::runtime_error> *result;

  void set_value() && noexcept { check(false); }
  void set_stopped() && noexcept { check(false); }
  void set_error(sf::runtime_error error) && noexcept {
    check(!*result);
    result->emplace(error);
  }
};

using io_sender = decltype(std::declval<sf::io::scheduler>().schedule());

struct owned_drain {
  sf::runtime &runtime;
  int &timer_result;
  std::atomic<bool> sealed{};
  bool busy{};

  static constexpr auto timer_layout =
      *ex::static_connection_requirements<io_sender, timer_receiver>();
  alignas(timer_layout.alignment)
      std::array<std::byte, timer_layout.bytes> timer_bytes{};
  ex::static_operation_storage timer_storage{timer_bytes};
  std::optional<ex::static_operation> timer{};

  struct receiver {
    using receiver_concept = ex::receiver_t;
    owned_drain *self;

    void set_value() && noexcept {
      // The I/O owner invokes this outside the queue lock. It cannot deliver
      // the new timer until this callback has sealed roots and returned.
      auto prepared = ex::try_prepare_static_connection(
          self->timer_storage, self->runtime.io_scheduler().schedule_after(5ms),
          timer_receiver{&self->timer_result});
      check(prepared.has_value());
      self->timer.emplace(std::move(*prepared));
      ex::start(*self->timer);
      self->runtime.request_shutdown(sf::shutdown_mode::drain);
      self->sealed.store(true, std::memory_order_release);
      self->sealed.notify_one();
    }

    void set_error(sf::runtime_error error) && noexcept {
      check(error == sf::runtime_error::busy);
      self->busy = true; // Admission errors complete inline.
    }

    void set_stopped() && noexcept { check(false); }
  };
};

struct arenas {
  // Ten affine segments and several native requests exercise trace pressure.
  static constexpr auto elements = 40'960U;
  alignas(64) std::array<float, elements> input{};
  alignas(64) std::array<float, elements> output{};
  sf::memory::root_account root;
  sf::memory::arena read{root};
  sf::memory::arena write{root};
  sf::memory::reclamation_domain reclamation;
  std::uint64_t read_generation{};
  std::uint64_t write_generation{};

  arenas() {
    check(root.configure(2 * sizeof(input), 64, 2).has_value());
    check(reclamation.start({2 * sizeof(input), 2}).has_value());
    const sf::memory::arena_descriptor descriptor{sizeof(input), 64};
    auto a = reclamation.prepare(read, descriptor,
                                 std::as_writable_bytes(std::span{input}));
    auto b = reclamation.prepare(write, descriptor,
                                 std::as_writable_bytes(std::span{output}));
    check(a.has_value() && b.has_value());
    read_generation = a->generation;
    write_generation = b->generation;
  }

  ~arenas() {
    check(read.detach_returns() && write.detach_returns());
    static_cast<void>(reclamation.reclaim());
    check(reclamation.finish().has_value());
  }

  auto binding() noexcept -> sf::runtime_storage {
    return {&root, &reclamation, &read, &write};
  }
};

void drive_to_retirement(sf::runtime &runtime) {
  constexpr std::array lanes{sf::runtime_lane::io, sf::runtime_lane::cpu,
                             sf::runtime_lane::retirement};
  auto const limit = std::chrono::steady_clock::now() + 5s;
  std::array<bool, lanes.size()> detached{};
  for (;;) {
    unsigned retired = 0;
    for (std::size_t index = 0; index != lanes.size(); ++index) {
      if (!detached[index]) {
        const auto progress = runtime.drive(lanes[index], 4);
        check(progress != sf::runtime_progress::wrong_agent);
        detached[index] = progress == sf::runtime_progress::retired;
      }
      retired += detached[index];
    }
    if (retired == lanes.size())
      return;
    check(std::chrono::steady_clock::now() < limit);
    std::this_thread::yield();
  }
}

auto verify_startup(sf::runtime_config &config)
    -> std::expected<sf::runtime_owner, sf::initialization_error> {
  const auto full = config.backing;
  config.backing = full.first(full.size() - 2);
  const auto short_backing = sf::make_runtime(config);
  check(!short_backing && short_backing.error().cause ==
                              sf::initialization_failure::short_backing);
  config.backing = full.subspan(1);
  const auto misaligned = sf::make_runtime(config);
  check(!misaligned && misaligned.error().cause ==
                           sf::initialization_failure::misaligned_backing);
  config.backing = full.first(full.size() - 1);
  auto *original_control = config.control;
  config.control = std::construct_at(
      reinterpret_cast<sf::runtime_control *>(config.backing.data()));
  const auto overlapping = sf::make_runtime(config);
  check(!overlapping && overlapping.error().cause ==
                            sf::initialization_failure::overlapping_backing);
  std::destroy_at(config.control);
  config.control = original_control;

  constexpr std::array steps{sf::runtime_startup_step::bind_control,
                             sf::runtime_startup_step::start_cpu,
                             sf::runtime_startup_step::start_retirement,
                             sf::runtime_startup_step::start_io,
                             sf::runtime_startup_step::ready_io};
  config.checkpoint = +[](void *context,
                          sf::runtime_startup_step step) noexcept {
    return step == *static_cast<sf::runtime_startup_step *>(context) ? EAGAIN
                                                                     : 0;
  };
  for (auto step : steps) {
    config.checkpoint_context = &step;
    const auto prior_starts = starts.load();
    const auto prior_joins = joins.load();
    auto failed = sf::make_runtime(config);
    check(!failed && config.control->idle());
    const auto expected =
        config.agent_mode == sf::runtime_agent_mode::caller_driven
            ? 0U
            : std::min(static_cast<unsigned>(step), 3U);
    check(starts.load() == prior_starts + expected);
    check(joins.load() == prior_joins + expected);
    if (failed.error().native_status != EAGAIN) {
      // Unsupported local native environment. The earlier checkpoints
      // exercised pre-publication unwind even without a usable ring.
      check(failed.error().field == sf::runtime_field::native_io);
      check(failed.error().cause == sf::initialization_failure::unsupported ||
            failed.error().native_status == EPERM ||
            failed.error().native_status == EACCES ||
            failed.error().native_status == ENOSYS ||
            failed.error().native_status == EOPNOTSUPP);
      config.checkpoint = nullptr;
      config.checkpoint_context = nullptr;
      return failed;
    }
  }
  config.checkpoint = nullptr;
  config.checkpoint_context = nullptr;
  const auto prior_starts = starts.load();
  const auto prior_joins = joins.load();
  auto runtime = sf::make_runtime(config);
  check(runtime.has_value());
  check(starts.load() == prior_starts + config.authorized_threads);
  check(joins.load() == prior_joins);
  return runtime;
}

int completion_flight(int cpu, std::string_view scenario) {
  arenas memory;
  sf::runtime_control control;
  sf::runtime_config config{.agent_mode = sf::runtime_agent_mode::runtime_owned,
                            .cpu = cpu,
                            .authorized_threads = 3,
                            .development_probe = true,
                            .storage = memory.binding(),
                            .control = &control};
  const auto layout = sf::runtime_requirements(config);
  check(layout.has_value());
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment,
                         std::max(layout->bytes, layout->control_bytes) + 1) ==
        0);
  const std::unique_ptr<void, decltype(&std::free)> backing{allocation,
                                                            &std::free};
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes + 1};
  auto runtime = verify_startup(config);
  if (!runtime)
    return 77;

  namespace fl = sf::flow;
  const bool vector = scenario == "completion-vector-owned";
  auto input = memory.read.try_reserve(memory.read_generation);
  auto output = memory.write.try_reserve(memory.write_generation);
  check(input && output);
  const std::array leases{input->materialize(), output->materialize()};
  const std::array bindings{fl::binding{&leases[0], leases[0].identity()},
                            fl::binding{&leases[1], leases[1].identity()}};
  using enum sf::memory::access_mode;
  const std::array accesses{fl::access{0, 0, 64, read_only},
                            fl::access{1, 0, 64, read_write}};
  handoff_boundary probe{.timeout = scenario == "completion-timeout-owned",
                         .vector_end =
                             vector ? leases[1].bytes().data() + 64 : nullptr};
  std::array nodes{fl::node{{fl::domain::cpu, 0, 0}, {}}};
  std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
      &probe, +[](void *context, fl::node_id, fl::stage const &) noexcept {
        cross_completion_boundary(*static_cast<handoff_boundary *>(context));
        return fl::outcome::success;
      }}};
  if (vector) {
    const auto kernel =
        sf::cpu::register_kernel((*runtime)->vector_scheduler(), {});
    check(kernel.has_value());
    stages[0] = sf::runtime_vector_stage{*kernel, 0, 1, {}, {1.0F, 1.0F}};
    nodes[0].accesses = accesses;
  }
  const auto resources =
      vector ? std::span{bindings}.subspan(0) : std::span<fl::binding const>{};
  handoff.store(&probe);
  const sf::runtime_flow_completion completion{
      &probe, +[](void *context, sf::runtime_flow_result result) noexcept {
        auto &probe = *static_cast<handoff_boundary *>(context);
        check(result.nodes.size() == 1 &&
              result.nodes.front().outcome == fl::outcome::success);
        probe.delivered.store(true);
        probe.terminal.release();
      }};
  const auto submit = [&] {
    const auto limit = actual_steady_now() + 5s;
    for (;;) {
      auto accepted = (*runtime)->try_submit({nodes, {}, resources, {}}, stages,
                                             {}, completion);
      if (accepted)
        return;
      check(accepted.error() == fl::flow_error::contended ||
            accepted.error() == fl::flow_error::frontier_exhausted);
      check(actual_steady_now() < limit);
      std::this_thread::yield();
    }
  };
  submit();
  check(probe.terminal.try_acquire_for(5s));
  if (vector)
    check(memory.output[0] == 1.0F);
  check(probe.crossed && probe.progress_retries == retry_status.size() &&
        probe.wait_retries == retry_status.size());
  submit(); // The CPU's notifier tail still owns the worker.
  probe.release_tail.release();
  check(probe.terminal.try_acquire_for(5s));
  (*runtime)->request_shutdown(sf::shutdown_mode::drain);
  check((*runtime)->join() == sf::runtime_join::joined);
  handoff.store(nullptr);
  return 0;
}

int flight(sf::runtime_agent_mode mode, int cpu, bool cancel) {
  arenas memory;
  sf::runtime_control identity;
  sf::runtime_config config{
      .agent_mode = mode,
      .cpu = cpu,
      .authorized_threads =
          mode == sf::runtime_agent_mode::runtime_owned ? 3U : 0U,
      .development_probe = true,
      .storage = memory.binding(),
      .control = &identity,
  };
  auto layout = sf::runtime_requirements(config);
  check(layout.has_value() && layout->notifier_descriptors == 1 &&
        layout->file_descriptors == 2 &&
        layout->control_bytes == sizeof(sf::runtime_control) &&
        layout->control_alignment == alignof(sf::runtime_control));
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment,
                         std::max(layout->bytes, layout->control_bytes) + 1) ==
        0);
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes + 1};
  const auto heap_before = allocations.load();
  auto runtime = verify_startup(config);
  if (!runtime) {
    std::fprintf(
        stderr,
        "native runtime unavailable: cause=%u field=%u errno=%d stage=%d\n",
        static_cast<unsigned>(runtime.error().cause),
        static_cast<unsigned>(runtime.error().field),
        runtime.error().native_status, runtime.error().provider_stage);
    std::free(allocation);
    return 77;
  }
  auto io = (*runtime)->io_scheduler();
  auto cpu_scheduler = (*runtime)->task_scheduler();
  auto late = (*runtime)->when_quiescent();
  int timer_result = 0;
  int observed = 0;
  auto timer = ex::connect(io.schedule_after(cancel ? 1h : 5ms),
                           timer_receiver{&timer_result});
  auto observer = ex::connect(late, wait_receiver{&observed});
  if (mode == sf::runtime_agent_mode::caller_driven)
    ex::start(timer);
  ex::start(observer);
  std::array<int, 7> waiting{};
  auto extra_timers = [&]<std::size_t... Index>(std::index_sequence<Index...>) {
    return std::array{ex::connect(io.schedule_after(1h),
                                  schedule_receiver{&waiting[Index]})...};
  }(std::make_index_sequence<waiting.size()>{});
  if (cancel) {
    for (auto &pending : extra_timers)
      ex::start(pending);
    std::optional<sf::runtime_error> exhausted;
    auto overflow =
        ex::connect(io.schedule_after(1h), rejected_timer_receiver{&exhausted});
    ex::start(overflow);
    check(exhausted == sf::runtime_error::capacity);
  }
  std::optional<sf::runtime_error> invalid_deadline;
  auto overflow = ex::connect(io.schedule_after(std::chrono::hours::max()),
                              rejected_timer_receiver{&invalid_deadline});
  ex::start(overflow);
  check(invalid_deadline == sf::runtime_error::invalid_deadline);
  owned_drain drain{.runtime = **runtime, .timer_result = timer_result};
  constexpr auto kickoff_layout =
      *ex::static_connection_requirements<io_sender, owned_drain::receiver>();
  alignas(kickoff_layout.alignment) std::array<std::byte, kickoff_layout.bytes>
      kickoff_bytes{};
  ex::static_operation_storage kickoff_storage{kickoff_bytes};
  std::optional<ex::static_operation> kickoff;
  int cpu_result = 0;
  auto cpu_work = ex::connect(ex::schedule(cpu_scheduler),
                              schedule_receiver{&cpu_result, &**runtime});
  if (mode == sf::runtime_agent_mode::caller_driven) {
    ex::start(cpu_work);
    check((*runtime)->join() == sf::runtime_join::would_deadlock);
    check((*runtime)->drive(sf::runtime_lane::cpu, 4) ==
          sf::runtime_progress::progress);
    check(cpu_result == 1);
  }

  const int input = ::memfd_create("sched-flow runtime input", MFD_CLOEXEC);
  const int output = ::memfd_create("sched-flow runtime output", MFD_CLOEXEC);
  const int result_fd = ::dup(output);
  check(input >= 0 && output >= 0 && result_fd >= 0);
  std::array<float, arenas::elements> values;
  for (std::size_t index = 0; index != values.size(); ++index)
    values[index] = static_cast<float>(index);
  check(::pwrite(input, values.data(), sizeof(values), 0) == sizeof(values));
  auto input_file = sf::runtime_file::inspect(input);
  auto output_file = sf::runtime_file::inspect(output);
  auto buffer = memory.read.try_reserve(memory.read_generation);
  auto result = memory.write.try_reserve(memory.write_generation);
  check(input_file && output_file && buffer && result);

  observations invalid{};
  auto invalid_root =
      ex::connect((*runtime)->transform_file({}), file_receiver{&invalid});
  ex::start(invalid_root);
  check(invalid.deliveries == 1 &&
        invalid.rejection == sf::runtime_error::invalid_request);

  const auto output_bytes = std::as_bytes(std::span{memory.output});
  handoff_boundary file_probe{.timeout = false,
                              .vector_end =
                                  output_bytes.data() + output_bytes.size()};
  const bool owned = mode == sf::runtime_agent_mode::runtime_owned;
  observations work{.runtime = &**runtime,
                    .handoff = owned ? &file_probe : nullptr};
  if (owned)
    handoff.store(&file_probe);
  auto operation = ex::connect(
      (*runtime)->transform_file({*input_file,
                                  *output_file,
                                  buffer->materialize(),
                                  result->materialize(),
                                  0,
                                  0,
                                  {2.0F, 1.0F},
                                  std::chrono::steady_clock::now() + 5s}),
      file_receiver{&work});
  ex::start(operation);
  if (cancel) {
    // Let READ publish and register its stop callback before cancelling.
    check((*runtime)->drive(sf::runtime_lane::io, 2) ==
          sf::runtime_progress::progress);
  }
  if (mode == sf::runtime_agent_mode::runtime_owned) {
    constexpr unsigned max_attempts = 128;
    unsigned busy_attempts = 0;
    for (; busy_attempts != max_attempts; ++busy_attempts) {
      auto prepared = ex::try_prepare_static_connection(
          kickoff_storage, io.schedule(), owned_drain::receiver{&drain});
      check(prepared.has_value());
      kickoff.emplace(std::move(*prepared));
      drain.busy = false;
      ex::start(*kickoff);
      if (!drain.busy)
        break;
      kickoff.reset();
      std::this_thread::yield();
    }
    check(kickoff.has_value());
    drain.sealed.wait(false, std::memory_order_acquire);
    std::printf("runtime-owned timer kickoff busy retries: %u\n",
                busy_attempts);
  } else {
    (*runtime)->request_shutdown(cancel ? sf::shutdown_mode::cancel
                                        : sf::shutdown_mode::drain);
  }
  int rejected_cpu = 0;
  auto rejected_work = ex::connect(ex::schedule(cpu_scheduler),
                                   schedule_receiver{&rejected_cpu});
  ex::start(rejected_work);
  check(rejected_cpu == -1);
  observations rejected{};
  auto rejected_root =
      ex::connect((*runtime)->transform_file({}), file_receiver{&rejected});
  observations stale{};
  auto stale_root =
      ex::connect((*runtime)->transform_file({}), file_receiver{&stale});
  ex::start(rejected_root);
  check(rejected.deliveries == 1 &&
        rejected.rejection == sf::runtime_error::closed);

  if (mode == sf::runtime_agent_mode::caller_driven) {
    drive_to_retirement(**runtime);
    check(cpu_result == 1);
  } else {
    check(file_probe.terminal.try_acquire_for(5s));
    check(file_probe.crossed && file_probe.entered.load());
    file_probe.release_tail.release();
  }
  check((*runtime)->join() == sf::runtime_join::joined);
  if (owned)
    handoff.store(nullptr);
  check(starts.load() == joins.load());
  check(observed == 1 && timer_result == (cancel ? -1 : 1));
  if (cancel) {
    for (auto value : waiting)
      check(value == -1);
  }
  check(work.deliveries == 1 &&
        work.self_join == sf::runtime_join::would_deadlock);
  const auto metrics = (*runtime)->metrics();
  check(metrics.offers.offered == 3 && metrics.offers.accepted == 1 &&
        metrics.offers.rejected == 2 && metrics.offers.delivered == 1 &&
        !metrics.offers.unfinished);
  check(metrics.retention &&
        metrics.retention->retained == memory.root.try_usage()->retained &&
        metrics.retention->reserved == memory.root.try_usage()->reserved);
  if (!cancel) {
    // Both execution-lane trace readers stayed paused throughout the transfer.
    // Compare dropped-plus-readable CPU events to all admitted segments.
    const auto &queue_delay = metrics.offers.cpu_queue_delay;
    const auto segments = std::accumulate(queue_delay.begin(),
                                          queue_delay.end(), std::uint64_t{});
    check(segments == 10 && metrics.trace_losses[1] > 0);
    std::array<sf::runtime_trace_event, sf::runtime_trace_capacity> trace{};
    const auto cpu_records =
        (*runtime)->drain_trace(sf::runtime_trace_lane::cpu, trace);
    check(cpu_records == trace.size() &&
          cpu_records + metrics.trace_losses[2] == 4 * segments);
    const auto io_records =
        (*runtime)->drain_trace(sf::runtime_trace_lane::io, trace);
    const auto &device_service = metrics.offers.device_service;
    const auto requests = std::accumulate(
        device_service.begin(), device_service.end(), std::uint64_t{});
    // Four phases per native request, two phases per callback retirement,
    // four terminal nodes, three successors, four cleanup phases, and delivery.
    constexpr auto fixed_io_events = 2 * 2 + 4 + 3 + 4 + 2;
    check(requests == 6 && io_records == trace.size() &&
          io_records + metrics.trace_losses[1] ==
              4 * requests + fixed_io_events);
    std::uint64_t logical = 0;
    std::uint64_t previous_native = 0;
    unsigned suffix_commits = 0;
    for (auto const &event : trace) {
      if (event.node != 0 || !event.request)
        continue;
      check(event.request->valid());
      if (event.transition == sf::runtime_transition::admission_eligible) {
        check(event.request->native_id == 0);
        if (!logical)
          logical = event.request->logical_id;
        check(event.request->logical_id == logical);
      }
      if (event.transition == sf::runtime_transition::native_committed) {
        check(event.request->logical_id == logical &&
              event.request->native_id > previous_native);
        previous_native = event.request->native_id;
        ++suffix_commits;
      }
    }
    check(suffix_commits == 3);
  }
  check(::fcntl(input, F_GETFD) < 0 && errno == EBADF);
  check(::fcntl(output, F_GETFD) < 0 && errno == EBADF);
  runtime = std::unexpected(sf::initialization_error{});
  std::free(allocation);
  check(!identity.idle());
  ex::start(stale_root);
  check(stale.deliveries == 1 && stale.rejection == sf::runtime_error::closed);
  int late_result = 0;
  auto late_observer = ex::connect(late, wait_receiver{&late_result});
  ex::start(late_observer);
  check(late_result == 1);
  auto late_io = ex::connect(ex::schedule(io), schedule_receiver{&late_result});
  ex::start(late_io);
  check(late_result == -1);
  auto late_cpu =
      ex::connect(ex::schedule(cpu_scheduler), schedule_receiver{&late_result});
  ex::start(late_cpu);
  check(late_result == -1);

  if (cancel) {
    check(work.failure.has_value());
    const auto &cause = work.failure->cause;
    if (const auto *error = std::get_if<sf::io::io_error>(&cause))
      check(error->stop == sf::io::stop_reason::shutdown);
    else
      check(std::get<sf::io::stop_reason>(cause) ==
            sf::io::stop_reason::shutdown);
    check(!work.failure->cleanup_errors[0] && !work.failure->cleanup_errors[1]);
  } else {
    check(!work.failure && work.result.read.bytes == sizeof(values) &&
          work.result.written.bytes == sizeof(values));
    check(memory.reclamation.reclaim() == 1);
    check(memory.root.try_usage()->retained == sizeof(values));
    check(::pread(result_fd, values.data(), sizeof(values), 0) ==
          sizeof(values));
    for (std::size_t index = 0; index != values.size(); ++index)
      check(values[index] == static_cast<float>(index) * 2.0F + 1.0F &&
            memory.output[index] == values[index]);
    work.result.output.reset();
    check(memory.reclamation.reclaim() == 1);
    check(memory.root.try_usage()->retained == 0);
  }
  check(::close(result_fd) == 0);
  check(allocations.load() == heap_before);
  return 0;
}

struct lease_return_probe {
  const std::thread::id maintenance = std::this_thread::get_id();
  bool pause_notify{};
  std::binary_semaphore entered{0};
  std::binary_semaphore resume{0};
  std::atomic<unsigned> notifications{};
  std::atomic<unsigned> unmaps{};
  std::span<std::byte> mapping{};

  auto backend(std::size_t page) noexcept -> sf::memory::arena_backend {
    return {this, page,
            +[](void *context, std::size_t bytes) noexcept
                -> std::expected<std::span<std::byte>, int> {
              auto *base = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
              if (base == MAP_FAILED)
                return std::unexpected(errno);
              auto &probe = *static_cast<lease_return_probe *>(context);
              probe.mapping = {static_cast<std::byte *>(base), bytes};
              return probe.mapping;
            },
            nullptr,
            +[](void *context, std::span<std::byte> bytes) noexcept {
              auto &probe = *static_cast<lease_return_probe *>(context);
              check(std::this_thread::get_id() == probe.maintenance,
                    "output unmapped outside the maintenance thread");
              check(bytes.data() == probe.mapping.data() &&
                    bytes.size() == probe.mapping.size());
              check(::munmap(bytes.data(), bytes.size()) == 0);
              probe.mapping = {};
              ++probe.unmaps;
            }};
  }

  auto signal() noexcept -> sf::memory::arena_return_signal {
    // This is an observable substitute for a notification target. Keep it
    // live after detachment so even an erroneous late call can be counted.
    return {this, +[](void *context) noexcept {
              auto &probe = *static_cast<lease_return_probe *>(context);
              check(++probe.notifications == 1 && probe.pause_notify,
                    "unexpected output return notification");
              check(std::this_thread::get_id() != probe.maintenance);
              probe.entered.release();
              check(probe.resume.try_acquire_for(5s),
                    "shutdown coordinator did not release notification");
            }};
  }
};

int lease_return_flight(int cpu, bool after_join) {
  const auto page = ::sysconf(_SC_PAGESIZE);
  check(page > 0);
  const auto extent = static_cast<std::size_t>(page);
  constexpr std::array input{0.0F, 2.0F, 4.0F, 6.0F};
  constexpr std::array expected{1.0F, 5.0F, 9.0F, 13.0F};
  alignas(64) std::array<std::byte, 64> read_backing{};
  lease_return_probe probe{.pause_notify = !after_join};
  sf::memory::root_account root;
  sf::memory::arena read{root};
  sf::memory::arena output{root};
  sf::memory::reclamation_domain reclamation;
  check(root.configure(extent + read_backing.size(), 64, 2).has_value());
  check(reclamation.start({extent + read_backing.size(), 2}).has_value());
  const sf::memory::arena_descriptor descriptor{sizeof(input), 64};
  const auto read_ready = reclamation.prepare(read, descriptor, read_backing);
  const auto output_ready = reclamation.prepare(
      output, descriptor, probe.backend(extent), probe.signal());
  check(read_ready && output_ready);

  sf::runtime_control control;
  sf::runtime_config config{.agent_mode = sf::runtime_agent_mode::caller_driven,
                            .cpu = cpu,
                            .development_probe = true,
                            .storage = {&root, &reclamation, &read, &output},
                            .control = &control};
  const auto layout = sf::runtime_requirements(config);
  check(layout.has_value());
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment, layout->bytes) == 0);
  std::unique_ptr<void, decltype(&std::free)> backing{allocation, std::free};
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes};
  auto owner = sf::make_runtime(config);
  if (!owner) {
    const auto &error = owner.error();
    check(error.field == sf::runtime_field::native_io &&
          (error.cause == sf::initialization_failure::unsupported ||
           error.native_status == EPERM || error.native_status == EACCES ||
           error.native_status == ENOSYS || error.native_status == EOPNOTSUPP));
    check(read.detach_returns() && output.detach_returns());
    check(reclamation.reclaim() == 2 && reclamation.finish().has_value());
    return 77;
  }
  auto &runtime = **owner;
  observations work{.runtime = &runtime};
  {
    const int source_fd = ::memfd_create("managed lease source", MFD_CLOEXEC);
    const int sink_fd = ::memfd_create("managed lease sink", MFD_CLOEXEC);
    check(source_fd >= 0 && sink_fd >= 0);
    check(::pwrite(source_fd, input.data(), sizeof(input), 0) == sizeof(input));
    auto source = sf::runtime_file::inspect(source_fd);
    auto sink = sf::runtime_file::inspect(sink_fd);
    auto read_reservation = read.try_reserve(read_ready->generation);
    auto output_reservation = output.try_reserve(output_ready->generation);
    check(source && sink && read_reservation && output_reservation);
    auto op = ex::connect(
        runtime.transform_file({*source,
                                *sink,
                                read_reservation->materialize(),
                                output_reservation->materialize(),
                                0,
                                0,
                                {2.0F, 1.0F},
                                std::chrono::steady_clock::now() + 5s}),
        file_receiver{&work});
    ex::start(op);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!work.deliveries) {
      for (auto lane : {sf::runtime_lane::io, sf::runtime_lane::cpu,
                        sf::runtime_lane::retirement}) {
        const auto progress = runtime.drive(lane, 1);
        check(progress == sf::runtime_progress::progress ||
              progress == sf::runtime_progress::idle);
      }
      check(std::chrono::steady_clock::now() < deadline);
      std::this_thread::yield();
    }
    check(work.deliveries == 1 && !work.failure && !work.rejection);
    check(work.result.read.bytes == sizeof(input) &&
          work.result.written.bytes == sizeof(expected));
    check(::fcntl(source_fd, F_GETFD) < 0 && errno == EBADF);
    check(::fcntl(sink_fd, F_GETFD) < 0 && errno == EBADF);
  }
  check(output.owns(work.result.output) &&
        output.state() == sf::memory::arena_state::ready);
  check(probe.notifications == 0 && probe.unmaps == 0);
  auto result = std::move(work.result.output);
  if (after_join) {
    runtime.request_shutdown(sf::shutdown_mode::drain);
    drive_to_retirement(runtime);
    check(runtime.join() == sf::runtime_join::joined);
    owner = std::unexpected(sf::initialization_error{});
    backing.reset();
    check(control.idle());
    const auto closed = output.try_reserve(output_ready->generation);
    check(!closed && closed.error() == sf::memory::memory_error::arena_closed);
    check(reclamation.reclaim() == 1 && reclamation.used() == extent &&
          probe.unmaps == 0 && root.try_usage()->retained == extent);
  }

  check(std::ranges::equal(result.bytes(), std::as_bytes(std::span{expected})));
  std::jthread returning([lease = std::move(result)]() mutable {
    lease.reset();
    check(!lease);
  });
  if (!after_join) {
    check(probe.entered.try_acquire_for(5s), "online return did not notify");
    // A real shutdown turn must seal arena returns and wait for the callback
    // tail. Runtime join already implies this wait has finished.
    runtime.request_shutdown(sf::shutdown_mode::drain);
    static_cast<void>(runtime.drive(sf::runtime_lane::io, 1));
    const auto pending = runtime.shutdown_status();
    check(pending.requested && !pending.execution_quiescent &&
          !pending.managed_slot_occupied &&
          pending.last_io_obligation ==
              sf::runtime_io_shutdown_obligation::arena_returns);
    check(output.state() == sf::memory::arena_state::closing);
    check(reclamation.reclaim() == 1 && reclamation.used() == extent &&
          probe.unmaps == 0 && root.try_usage()->retained == 0);
    probe.resume.release();
    returning.join();
    check(probe.notifications == 1 && probe.unmaps == 0);
    drive_to_retirement(runtime);
    check(runtime.join() == sf::runtime_join::joined);
    owner = std::unexpected(sf::initialization_error{});
    backing.reset();
    check(control.idle());
  } else {
    returning.join();
    check(probe.notifications == 0);
  }
  check(root.try_usage()->retained == 0 && reclamation.used() == extent &&
        probe.unmaps == 0);
  // Query the live mapping without reading any returned lease bytes.
  unsigned char residency{};
  check(::mincore(probe.mapping.data(), probe.mapping.size(), &residency) == 0);
  check(reclamation.reclaim() == 1 && reclamation.used() == 0 &&
        probe.unmaps == 1 &&
        output.state() == sf::memory::arena_state::released);
  check(reclamation.reclaim() == 0 && reclamation.finish().has_value());
  return 0;
}

namespace fl = sf::flow;
using enum sf::memory::access_mode;
constexpr fl::route io_route{fl::domain::io, 0, 0};
constexpr fl::route cpu_route{fl::domain::cpu, 0, 0};
constexpr fl::route control_route{fl::domain::control, 0, 0};

enum class io_progress_case {
  immediate,
  due,
  future_callback,
  future_ring,
  future_cqe
};

struct io_progress_fixture {
  static constexpr std::size_t hot_count = 12;
  static constexpr std::size_t max_cold = 7;

  sf::runtime &runtime;
  std::size_t cold_count;
  io_progress_case test;
  std::array<unsigned, hot_count + max_cold> deliveries{};
  std::size_t served{};

  struct receiver {
    using receiver_concept = ex::receiver_t;
    io_progress_fixture &fixture;
    std::size_t index;

    void set_value() && noexcept { fixture.complete(index); }
    void set_error(sf::runtime_error) && noexcept { check(false); }
    void set_stopped() && noexcept { check(false); }
  };

  using operation = ex::connect_result_t<io_sender, receiver>;
  operation *work{};

  static constexpr auto future_layout =
      *ex::static_connection_requirements<io_sender, receiver>();
  alignas(future_layout.alignment)
      std::array<std::byte, future_layout.bytes> future_bytes{};
  ex::static_operation_storage future_storage{future_bytes};
  std::optional<ex::static_operation> future_timer{};
  sf::io::scheduler::clock::time_point future_due{};
  static constexpr std::size_t native_bytes = 64;
  std::optional<sf::runtime_file> native_file{};
  sf::memory::lease native_lease{};
  bool native_crossed{};
  bool native_done{};

  bool cqe() const noexcept { return test == io_progress_case::future_cqe; }

  bool future() const noexcept {
    return test == io_progress_case::future_callback ||
           test == io_progress_case::future_ring || cqe();
  }

  void maybe_shutdown() noexcept {
    if (served == hot_count + cold_count && (!cqe() || native_done))
      runtime.request_shutdown(sf::shutdown_mode::drain);
  }

  void begin_native() noexcept {
    check(native_file.has_value() && static_cast<bool>(native_lease));
    check(!io_progress_cqe_hook.cross);
    io_progress_cqe_hook = {this, +[](void *context) noexcept {
                              auto &self =
                                  *static_cast<io_progress_fixture *>(context);
                              // A real CQE is visible, but not yet consumed.
                              // Submit only; do not recursively drive the ring.
                              self.native_crossed = true;
                              ex::start(self.work[0]);
                              self.arm_future();
                            }};
    const std::array accesses{
        fl::access{0, 0, native_bytes, sf::memory::access_mode::read_write}};
    const std::array nodes{fl::node{io_route, accesses}};
    const std::array bindings{
        fl::binding{&native_lease, native_lease.identity()}};
    const std::array<sf::runtime_stage, 1> stages{sf::runtime_file_stage{
        sf::runtime_file_action::read_exactly, 0, 0, 0, std::nullopt}};
    const std::array files{*native_file};
    const sf::runtime_flow_completion finish{
        this, +[](void *context, sf::runtime_flow_result result) noexcept {
          auto &self = *static_cast<io_progress_fixture *>(context);
          check(self.native_crossed && !self.native_done);
          check(result.nodes.size() == 1 &&
                result.nodes[0].outcome == fl::outcome::success);
          const auto *read =
              std::get_if<sf::io::transfer_result>(&result.nodes[0].detail);
          check(read && read->bytes == native_bytes);
          check(result.file_close_errors.size() == 1 &&
                !result.file_close_errors[0]);
          self.native_done = true;
          self.maybe_shutdown();
        }};
    check(runtime.try_submit({nodes, {}, bindings, {}}, stages, files, finish)
              .has_value());
  }

  void arm_future() noexcept {
    // At least one immediate operation is already queued. The owner itself
    // publishes the timer, so no remote publisher races its queue admission.
    future_due = actual_steady_now() + 100ms;
    auto prepared = ex::try_prepare_static_connection(
        future_storage, runtime.io_scheduler().schedule_at(future_due),
        receiver{*this, hot_count});
    check(prepared.has_value());
    future_timer.emplace(std::move(*prepared));
    ex::start(*future_timer);
    check(actual_steady_now() < future_due, "test requires a future deadline");

    // Make the normal timer deadline cross in a known serial owner
    // segment. This proves a selection bound does not imply a time bound.
    const auto release = future_due + 1ms;
    if (test == io_progress_case::future_ring)
      io_progress_ring_hold = release;
    else
      while (actual_steady_now() < release)
        std::this_thread::sleep_until(release);
  }

  void complete(std::size_t index) noexcept {
    const auto entered = actual_steady_now();
    check(++deliveries[index] == 1);
    ++served;
    if (index >= hot_count) {
      if (future()) {
        check(!io_progress_ring_hold);
        check(entered >= future_due + 1ms,
              "timer delivered before the controlled owner segment ended");
        const auto preceding = cqe() ? 0U : 1U;
        check(served > preceding && served - preceding <= 8,
              "eligible timer exceeded eight queue selections");
      } else {
        check(served <= 8, "ready I/O work exceeded eight queue selections");
      }
    } else if (index + 1 < hot_count) {
      ex::start(work[index + 1]);
      if (index == 0 && future() && !cqe())
        arm_future();
    }

    maybe_shutdown();
  }

  struct kickoff_receiver {
    using receiver_concept = ex::receiver_t;
    io_progress_fixture &fixture;
    bool &busy;

    void set_value() && noexcept {
      if (fixture.cqe()) {
        fixture.begin_native();
        return;
      }
      ex::start(fixture.work[0]);
      if (!fixture.future())
        for (std::size_t n = 0; n != fixture.cold_count; ++n)
          ex::start(fixture.work[hot_count + n]);
    }

    void set_error(sf::runtime_error error) && noexcept {
      check(error == sf::runtime_error::busy);
      busy = true;
    }

    void set_stopped() && noexcept { check(false); }
  };
};

int io_progress_flight(sf::runtime_agent_mode mode, int cpu) {
  const bool caller = mode == sf::runtime_agent_mode::caller_driven;
  for (const auto cold_count : {1U, 7U}) {
    for (const auto test :
         {io_progress_case::immediate, io_progress_case::due,
          io_progress_case::future_callback, io_progress_case::future_ring,
          io_progress_case::future_cqe}) {
      if (cold_count != 1 && test != io_progress_case::immediate &&
          test != io_progress_case::due)
        continue;
      arenas memory;
      sf::runtime_control control;
      sf::runtime_config config{.agent_mode = mode,
                                .cpu = cpu,
                                .authorized_threads = caller ? 0U : 3U,
                                .development_probe = true,
                                .storage = memory.binding(),
                                .control = &control};
      const auto layout = sf::runtime_requirements(config);
      check(layout.has_value());
      void *allocation{};
      const auto status =
          ::posix_memalign(&allocation, layout->alignment, layout->bytes);
      check(status == 0);
      std::unique_ptr<void, decltype(&std::free)> backing{allocation,
                                                          std::free};
      config.backing = {static_cast<std::byte *>(allocation), layout->bytes};
      auto owner = sf::make_runtime(config);
      if (!owner) {
        std::fprintf(stderr, "native runtime unavailable: errno=%d stage=%d\n",
                     owner.error().native_status, owner.error().provider_stage);
        return 77;
      }

      auto &runtime = **owner;
      const auto io = runtime.io_scheduler();
      io_progress_fixture fixture{runtime, cold_count, test};
      const auto due = sf::io::scheduler::clock::now();
      auto work = [&]<std::size_t... N>(std::index_sequence<N...>) {
        return std::array{
            ex::connect(test == io_progress_case::due && N >= fixture.hot_count
                            ? io.schedule_at(due)
                            : io.schedule(),
                        io_progress_fixture::receiver{fixture, N})...};
      }(std::make_index_sequence<fixture.hot_count + fixture.max_cold>{});
      fixture.work = work.data();

      int native_fd = -1;
      std::array<std::byte, io_progress_fixture::native_bytes> payload{};
      if (fixture.cqe()) {
        native_fd = ::memfd_create("sched-flow timer CQE test", MFD_CLOEXEC);
        check(native_fd >= 0);
        payload.fill(std::byte{0x5a});
        check(::pwrite(native_fd, payload.data(), payload.size(), 0) ==
              static_cast<ssize_t>(payload.size()));
        auto file = sf::runtime_file::inspect(native_fd);
        auto lease = memory.read.try_reserve(memory.read_generation);
        check(file && lease);
        fixture.native_file = *file;
        fixture.native_lease = lease->materialize();
      }

      bool accepted = false;
      for (unsigned attempt = 0; attempt != 128; ++attempt) {
        bool busy = false;
        auto kickoff =
            ex::connect(io.schedule(),
                        io_progress_fixture::kickoff_receiver{fixture, busy});
        ex::start(kickoff);
        if (busy) {
          std::this_thread::yield();
          continue;
        }
        if (caller)
          drive_to_retirement(runtime);
        check(runtime.join() == sf::runtime_join::joined);
        accepted = true;
        break;
      }
      check(accepted && fixture.served == fixture.hot_count + cold_count);
      if (fixture.cqe()) {
        check(fixture.native_crossed && fixture.native_done);
        check(std::ranges::equal(
            fixture.native_lease.bytes().first(payload.size()), payload));
        check(::fcntl(native_fd, F_GETFD) < 0 && errno == EBADF);
      }
    }
  }
  return 0;
}

struct shutdown_deadline_fixture {
  std::binary_semaphore callback_entered{0};
  std::binary_semaphore release_callback{0};
  std::binary_semaphore quiescent{0};
  unsigned deliveries{};

  struct observer {
    using receiver_concept = ex::receiver_t;
    sf::runtime &runtime;
    shutdown_deadline_fixture &fixture;

    void set_value() && noexcept {
      check(runtime.shutdown_status().execution_quiescent);
      check(fixture.deliveries == 1);
      fixture.quiescent.release();
    }
    void set_error(sf::runtime_error) && noexcept { check(false); }
  };
};

int shutdown_deadline_flight(sf::runtime_agent_mode mode, int cpu) {
  const bool caller = mode == sf::runtime_agent_mode::caller_driven;
  sf::memory::root_account root;
  sf::memory::reclamation_domain reclamation;
  check(root.configure(128, 64, 2).has_value());
  check(reclamation.start({0, 1}).has_value());
  sf::runtime_control control;
  sf::runtime_config config{
      .agent_mode = mode,
      .cpu = cpu,
      .authorized_threads = caller ? 0U : 3U,
      .development_probe = true,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control};
  const auto layout = sf::runtime_requirements(config);
  check(layout.has_value());
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment,
                         std::max(layout->bytes, layout->control_bytes) + 1) ==
        0);
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes + 1};
  auto owner = verify_startup(config);
  if (!owner) {
    std::free(allocation);
    check(reclamation.finish().has_value());
    return 77;
  }
  using enum sf::runtime_io_shutdown_obligation;
  if (caller) {
    (*owner)->request_shutdown(sf::shutdown_mode::drain);
    const auto pending = (*owner)->shutdown_status();
    check(pending.requested && !pending.execution_quiescent &&
          !pending.root_publications_pending &&
          !pending.managed_slot_occupied && pending.cpu_work_pending == false &&
          !pending.callback_retirement_pending &&
          pending.last_io_obligation == none);
    drive_to_retirement(**owner);
    check((*owner)->join() == sf::runtime_join::joined);
    owner = std::unexpected(sf::initialization_error{});
    owner = sf::make_runtime(config);
    check(owner.has_value());
  }
  auto &runtime = **owner;
  const auto open = runtime.shutdown_status();
  check(!open.requested && !open.execution_quiescent &&
        open.last_io_obligation == none);

  shutdown_deadline_fixture fixture;
  const int fd = ::memfd_create("shutdown deadline", MFD_CLOEXEC);
  check(fd >= 0);
  const auto file = sf::runtime_file::inspect(fd);
  check(file.has_value());
  const std::array nodes{fl::node{control_route, {}}};
  const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
      &fixture, +[](void *context, fl::node_id, fl::stage const &) noexcept {
        auto &held = *static_cast<shutdown_deadline_fixture *>(context);
        held.callback_entered.release();
        check(held.release_callback.try_acquire_for(5s),
              "coordinator did not release application callback");
        return fl::outcome::success;
      }}};
  // The flow owns this descriptor until cleanup, after the control callback.
  const auto accepted = runtime.try_submit(
      {nodes, {}, {}, {}}, stages, std::span{&*file, 1},
      {&fixture, +[](void *context, sf::runtime_flow_result result) noexcept {
         check(result.nodes.size() == 1 &&
               result.nodes[0].outcome == fl::outcome::success);
         check(result.file_close_errors.size() == 1 &&
               !result.file_close_errors[0]);
         ++static_cast<shutdown_deadline_fixture *>(context)->deliveries;
       }});
  check(accepted.has_value());
  auto observer =
      ex::connect(runtime.when_quiescent(),
                  shutdown_deadline_fixture::observer{runtime, fixture});
  ex::start(observer);

  std::thread coordinator([&] {
    check(fixture.callback_entered.try_acquire_for(5s),
          "application callback did not enter");
    runtime.request_shutdown(sf::shutdown_mode::drain);
    const auto deadline = std::chrono::steady_clock::now() + 10ms;
    check(!fixture.quiescent.try_acquire_until(deadline),
          "runtime published quiescence while the callback was held");
    check(std::chrono::steady_clock::now() >= deadline);
    const auto heap_before = allocations.load();
    const auto pending = runtime.shutdown_status();
    check(allocations.load() == heap_before);
    check(pending.requested && !pending.execution_quiescent &&
          pending.last_io_obligation == application_callback &&
          pending.managed_slot_occupied);
    check(!control.idle() && ::fcntl(fd, F_GETFD) >= 0);
    fixture.release_callback.release();
    check(fixture.quiescent.try_acquire_for(5s),
          "runtime did not publish quiescence after release");
  });
  if (caller)
    drive_to_retirement(runtime);
  coordinator.join();
  const auto retired = runtime.shutdown_status();
  check(retired.requested && retired.execution_quiescent &&
        retired.last_io_obligation == none && !retired.managed_slot_occupied);
  check(runtime.join() == sf::runtime_join::joined);
  check(runtime.shutdown_status().execution_quiescent);
  check(::fcntl(fd, F_GETFD) < 0 && errno == EBADF);
  owner = std::unexpected(sf::initialization_error{});
  std::free(allocation);
  check(reclamation.finish().has_value());
  return 0;
}

struct scope_drain {
  ex::manual_execution_context delivery;
  ex::static_operation *child{};
  bool destroyed{};
  bool tail_returning{};
  unsigned runtime_rejections{};
  unsigned scope_rejections{};
  unsigned managed_deliveries{};
  unsigned scope_joins{};
  unsigned runtime_waits{};

  struct child_receiver {
    using receiver_concept = ex::receiver_t;
    scope_drain &state;

    void set_value() && noexcept {
      auto &saved = state;
      check(saved.managed_deliveries == 1 && !saved.destroyed);
      saved.child->reset();
      check(!saved.destroyed && !saved.delivery.run_one(),
            "scope join became deliverable in the child callback tail");
      saved.tail_returning = true;
    }
    void set_error(auto) && noexcept { check(false, "scoped child error"); }
    void set_stopped() && noexcept { check(false, "scoped child stopped"); }
  };

  struct join_receiver {
    using receiver_concept = ex::receiver_t;
    scope_drain &state;

    auto get_env() const noexcept {
      struct environment {
        decltype(state.delivery.get_scheduler()) scheduler;
        auto query(ex::get_scheduler_t) const noexcept { return scheduler; }
      };
      return environment{state.delivery.get_scheduler()};
    }
    void set_value() && noexcept {
      check(state.tail_returning && state.destroyed &&
                state.managed_deliveries == 1 && state.scope_joins++ == 0,
            "scope join delivered before child retirement or more than once");
    }
    void set_error(sf::ext::scope_join_error) && noexcept {
      check(false, "scope join delivery failed");
    }
  };

  struct observer {
    using receiver_concept = ex::receiver_t;
    sf::runtime &runtime;
    scope_drain &state;

    void set_value() && noexcept {
      const auto status = runtime.shutdown_status();
      check(state.managed_deliveries == 1 && state.tail_returning &&
                state.destroyed && state.runtime_waits++ == 0 &&
                status.execution_quiescent &&
                !status.root_publications_pending &&
                !runtime.metrics().managed_slot_occupied &&
                status.cpu_work_pending == false &&
                !status.callback_retirement_pending,
            "runtime quiescence delivered before downstream work retired");
    }
    void set_error(sf::runtime_error) && noexcept {
      check(false, "external runtime observer failed");
    }
  };
};

struct managed_scope_work {
  using sender_concept = ex::sender_t;
  using completion_signatures = ex::completion_signatures<ex::set_value_t()>;
  sf::runtime &runtime;
  scope_drain &state;

  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_t;
    sf::runtime &runtime;
    scope_drain &state;
    R receiver;

    void start() & noexcept {
      const std::array nodes{fl::node{control_route, {}}};
      const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
          nullptr, +[](void *, fl::node_id, const fl::stage &) noexcept {
            return fl::outcome::success;
          }}};
      const auto accepted = runtime.try_submit(
          {nodes, {}, {}, {}}, stages, {},
          {this, +[](void *context, sf::runtime_flow_result result) noexcept {
             auto &self = *static_cast<operation *>(context);
             check(result.nodes.size() == 1 &&
                   result.nodes[0].outcome == fl::outcome::success);
             check(self.runtime.shutdown_status().managed_slot_occupied);
             check(self.runtime.join() == sf::runtime_join::would_deadlock);
             int observed = 0;
             auto wait = ex::connect(self.runtime.when_quiescent(),
                                     wait_receiver{&observed});
             ex::start(wait);
             check(observed == -2 && self.state.runtime_rejections++ == 0);
             ex::set_value(std::move(self.receiver));
           }});
      check(accepted.has_value(), "managed root admission closed too early");
    }
  };

  template <class R>
    requires std::is_nothrow_constructible_v<std::remove_cvref_t<R>, R>
  auto connect(R &&receiver) const noexcept {
    return operation<std::remove_cvref_t<R>>{runtime, state,
                                             std::forward<R>(receiver)};
  }
};

int scope_drain_flight(int cpu) {
  sf::memory::root_account root;
  sf::memory::reclamation_domain reclamation;
  check(root.configure(128, 64, 2).has_value());
  check(reclamation.start({0, 1}).has_value());
  sf::runtime_control control;
  sf::runtime_config config{
      .agent_mode = sf::runtime_agent_mode::caller_driven,
      .cpu = cpu,
      .development_probe = true,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control};
  const auto layout = sf::runtime_requirements(config);
  check(layout.has_value());
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment, layout->bytes) == 0);
  const std::unique_ptr<void, decltype(&std::free)> backing{allocation,
                                                            &std::free};
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes};
  auto owner = sf::make_runtime(config);
  if (!owner) {
    const auto error = owner.error();
    check(error.field == sf::runtime_field::native_io &&
          (error.cause == sf::initialization_failure::unsupported ||
           error.native_status == EPERM || error.native_status == EACCES ||
           error.native_status == ENOSYS || error.native_status == EOPNOTSUPP));
    check(reclamation.finish().has_value());
    return 77;
  }
  auto &runtime = **owner;
  sf::ext::simple_counting_scope scope;
  ex::manual_execution_context downstream;
  scope_drain state;

  auto checked_work = ex::let_value(
      ex::continues_on(ex::schedule(runtime.task_scheduler()),
                       downstream.get_scheduler()),
      [&]() noexcept {
        return ex::read_env([&](const auto &env) noexcept {
          check(scope.try_join_from(env) ==
                    std::unexpected(
                        sf::ext::scope_join_prepare_error::self_dependency) &&
                state.scope_rejections++ == 0);
        });
      });
  auto work = scope.get_token().nest(
      ex::let_value(std::move(checked_work), [&]() noexcept {
        // This is a new root, so the coordinator must keep admission open.
        auto mark_destroyed = [](bool *flag) noexcept { *flag = true; };
        return ex::then(
            managed_scope_work{runtime, state},
            [&, lifetime = std::unique_ptr<bool, decltype(mark_destroyed)>(
                    &state.destroyed, mark_destroyed)]() noexcept {
              check(state.managed_deliveries++ == 0);
            });
      }));
  constexpr auto needs =
      *ex::static_connection_requirements<decltype(work),
                                          scope_drain::child_receiver>();
  alignas(needs.alignment) std::array<std::byte, needs.bytes> bytes{};
  ex::static_operation_storage storage{bytes};
  auto child = ex::try_prepare_static_connection(
      storage, std::move(work), scope_drain::child_receiver{state});
  check(child.has_value());
  state.child = &*child;
  ex::start(*child);
  scope.close();
  auto join = ex::connect(scope.join(), scope_drain::join_receiver{state});
  ex::start(join);
  auto observer = ex::connect(runtime.when_quiescent(),
                              scope_drain::observer{runtime, state});
  ex::start(observer);
  check(!state.scope_joins && !state.runtime_waits && !downstream.run_one());
  check(runtime.drive(sf::runtime_lane::cpu, 1) ==
        sf::runtime_progress::progress);
  check(!state.scope_rejections && !state.managed_deliveries &&
        !state.runtime_waits && !state.scope_joins);
  check(downstream.run_one());
  check(state.scope_rejections == 1 && !state.managed_deliveries &&
        !state.runtime_waits && !state.scope_joins);
  runtime.request_shutdown(sf::shutdown_mode::drain);
  check(runtime.shutdown_status().managed_slot_occupied);
  drive_to_retirement(runtime);
  check(state.runtime_rejections == 1 && state.runtime_waits == 1 &&
        !state.scope_joins && state.destroyed && storage.idle());
  check(state.delivery.run_one() && state.scope_joins == 1);
  check(runtime.join() == sf::runtime_join::joined);
  state.delivery.finish();
  downstream.finish();
  check(reclamation.finish().has_value());
  return 0;
}

struct managed_observations {
  sf::runtime *runtime{};
  fl::flow_handle identity;
  std::array<sf::runtime_node_result, 5> nodes{};
  std::array<sf::memory::lease, 2> output;
  unsigned deliveries{};
  unsigned tasks{};
  unsigned controls{};
  int cpu{};
  std::thread::id worker;
  bool caller_driven{};

  auto completion() noexcept -> sf::runtime_flow_completion {
    return {this, +[](void *context, sf::runtime_flow_result result) noexcept {
              auto &self = *static_cast<managed_observations *>(context);
              check(self.runtime->join() == sf::runtime_join::would_deadlock);
              const auto metrics = self.runtime->metrics();
              check(metrics.offers.unfinished && metrics.offers.delivered == 1);
              check(metrics.active_flows == 0 && metrics.managed_slot_occupied);
              self.identity = result.identity;
              std::ranges::copy(result.nodes, self.nodes.begin());
              std::ranges::move(result.future, self.output.begin());
              check(result.file_close_errors.size() == 2 &&
                    !result.file_close_errors[0] &&
                    !result.file_close_errors[1]);
              ++self.deliveries;
            }};
  }
  auto task() noexcept -> sf::runtime_task_stage {
    return {this, +[](void *context, fl::node_id id,
                      fl::stage const &stage) noexcept {
              auto &self = *static_cast<managed_observations *>(context);
              check((id == 2 || id == 4) && stage.target() == cpu_route);
              check(::sched_getcpu() == self.cpu);
              if (self.caller_driven) {
                const auto metrics = self.runtime->metrics();
                check(metrics.cpu && metrics.cpu->active_permits == 1 &&
                      metrics.cpu->occupied_slots == 1);
                check(metrics.active_flows == 1 && metrics.offers.unfinished);
              }
              self.worker = std::this_thread::get_id();
              ++self.tasks;
              return fl::outcome::success;
            }};
  }
  auto cleanup() noexcept -> sf::runtime_task_stage {
    return {this, +[](void *context, fl::node_id id,
                      fl::stage const &stage) noexcept {
              auto &self = *static_cast<managed_observations *>(context);
              check((id == 0 || id == 1) && stage.target() == control_route);
              check(self.tasks == 1);
              if (id == 0) {
                auto bytes = stage.writable_bytes(0);
                check(bytes.has_value());
                std::ranges::fill(*bytes, std::byte{0x2a});
              }
              ++self.controls;
              return fl::outcome::success;
            }};
  }
};

struct parallel_flow_observations {
  enum class scenario { join, failure, cancel, shutdown, mixed };
  scenario test;
  std::counting_semaphore<2> entered{0}, resume{0};
  std::binary_semaphore independent{0}, delivered{0};
  std::array<unsigned, 2> products{};
  std::array<sf::runtime_node_result, 5> results{};
  unsigned joined{}, cleaned{}, deliveries{};

  auto task() noexcept -> sf::runtime_task_stage {
    return {this, +[](void *context, fl::node_id id,
                      fl::stage const &stage) noexcept {
              auto &seen = *static_cast<parallel_flow_observations *>(context);
              seen.entered.release();
              if (seen.test == scenario::join || seen.test == scenario::mixed ||
                  (seen.test == scenario::failure && id == 1)) {
                check(seen.resume.try_acquire_for(5s));
                if (seen.test == scenario::failure)
                  return fl::outcome::failed;

                seen.products[seen.test == scenario::mixed ? 0 : id - 1] =
                    6 + id;
                return fl::outcome::success;
              }

              const auto deadline = std::chrono::steady_clock::now() + 5s;
              while (!stage.stop_requested()) {
                check(std::chrono::steady_clock::now() < deadline);
                std::this_thread::yield();
              }
              if (seen.test == scenario::shutdown && id == 1)
                return fl::outcome::success;

              return fl::outcome::stopped;
            }};
  }

  auto completion() noexcept -> sf::runtime_flow_completion {
    return {this, +[](void *context, sf::runtime_flow_result result) noexcept {
              auto &seen = *static_cast<parallel_flow_observations *>(context);
              check(++seen.deliveries == 1 && result.nodes.size() == 5);
              std::ranges::copy(result.nodes, seen.results.begin());
              seen.delivered.release();
            }};
  }
};

struct bitmap_observation {
  unsigned mask{};
  unsigned deliveries{};
  fl::flow_handle identity{};

  static auto task(void *context, fl::node_id id, fl::stage const &) noexcept
      -> fl::outcome {
    auto &seen = *static_cast<bitmap_observation *>(context);
    check(id < 5 && !(seen.mask & (1U << id)));
    if (id == 4)
      check(seen.mask == 15);
    seen.mask |= 1U << id;
    return fl::outcome::success;
  }

  static void complete(void *context, sf::runtime_flow_result result) noexcept {
    auto &seen = *static_cast<bitmap_observation *>(context);
    check(++seen.deliveries == 1 && result.identity == seen.identity);
    check(seen.mask == 31 && result.nodes.size() == 5);
    for (auto const &node : result.nodes)
      check(node.outcome == fl::outcome::success);
  }
};

void invalid_dispatch(void *context, sf::runtime_flow_result result) noexcept {
  check(++*static_cast<unsigned *>(context) == 1);
  check(result.nodes.size() == 1 &&
        result.nodes[0].outcome == fl::outcome::failed &&
        std::get<sf::cpu::dispatch_error>(result.nodes[0].detail) ==
            sf::cpu::dispatch_error::invalid_bindings);
}

void exercise_dispatch_failure(sf::runtime &runtime,
                               sf::memory::root_account &root) {
  // The graph accepts both accesses, but the affine kernel rejects unequal
  // lengths synchronously. The next graph needs every CPU slot.
  alignas(64) std::array<float, 16> input{}, output{};
  sf::memory::unit_slot source{root}, target{root};
  const std::array promises{
      sf::memory::reserve_request{
          &source, std::as_writable_bytes(std::span{input}), 64, 64},
      sf::memory::reserve_request{
          &target, std::as_writable_bytes(std::span{output}), 64, 64}};
  const std::array ranges{fl::access{0, 0, 64, read_only},
                          fl::access{1, 0, 32, read_write}};
  const std::array nodes{fl::node{cpu_route, ranges}};
  auto kernel = sf::cpu::register_kernel(runtime.vector_scheduler(), {});
  check(kernel.has_value());
  const std::array<sf::runtime_stage, 1> stages{
      sf::runtime_vector_stage{*kernel, 0, 1, {}, {2.0F, 1.0F}}};
  unsigned deliveries{};
  const fl::description plan{nodes, {}, {}, promises};
  const sf::runtime_flow_completion finish{&deliveries, invalid_dispatch};
  const auto accepted = runtime.try_submit(plan, stages, {}, finish);
  check(accepted.has_value());
  while (!deliveries) {
    const auto progress = runtime.drive(sf::runtime_lane::io, 1);
    check(progress == sf::runtime_progress::progress);
  }
  check(!runtime.metrics().managed_slot_occupied);
}

void exercise_completion_bitmap(sf::runtime &runtime) {
  const std::array nodes{fl::node{cpu_route, {}}, fl::node{cpu_route, {}},
                         fl::node{cpu_route, {}}, fl::node{cpu_route, {}},
                         fl::node{cpu_route, {}}};
  const std::array edges{fl::edge{0, 4}, fl::edge{1, 4}, fl::edge{2, 4},
                         fl::edge{3, 4}};
  using enum sf::runtime_lane;
  const auto drive = [&](sf::runtime_lane lane) {
    check(runtime.drive(lane, 1) == sf::runtime_progress::progress);
  };
  // Hold the owner back until several results are pending. Publish the
  // fourth before or after its first turn, then reuse the graph storage.
  for (unsigned initial : {4U, 2U}) {
    bitmap_observation seen{};
    std::array<sf::runtime_stage, 5> stages{};
    stages.fill(sf::runtime_task_stage{&seen, bitmap_observation::task});
    const auto accepted =
        runtime.try_submit({nodes, edges, {}, {}}, stages, {},
                           {&seen, bitmap_observation::complete});
    check(accepted.has_value());
    seen.identity = *accepted;
    drive(io);
    for (unsigned i = 0; i != initial; ++i)
      drive(cpu);
    drive(io);
    for (unsigned i = initial; i != 4; ++i)
      drive(cpu);
    check(seen.mask == 15 && !seen.deliveries);
    // Two turns consume all four results. Caller-driven dispatch still
    // waits for a separate turn so the caller can seal after readiness.
    drive(io);
    const auto ready = runtime.metrics().cpu;
    check(ready && !ready->occupied_slots);
    drive(io);
    const auto usage = runtime.metrics().cpu;
    check(usage && usage->occupied_slots == 1);
    drive(cpu);
    while (!seen.deliveries)
      drive(io);
    check(!runtime.metrics().managed_slot_occupied);
  }
}

struct flow_sink {
  using receiver_concept = ex::receiver_t;
  struct environment {
    sf::inplace_stop_token token;
    auto query(sf::get_stop_token_t) const noexcept { return token; }
  };
  struct result {
    unsigned calls{};
    sf::runtime_flow_report report{};
    std::optional<fl::flow_error> rejected{};
    std::optional<sf::runtime_flow_failure_kind> failure{};
    bool stopped{};
    void *operation{};
    void (*destroy)(void *) noexcept {};
    std::binary_semaphore done{0};
    void finish() noexcept {
      check(++calls == 1);
      if (destroy)
        destroy(operation);
      done.release();
    }
  };
  result *out;
  sf::inplace_stop_token token{};
  auto get_env() const noexcept { return environment{token}; }
  void set_value(sf::runtime_flow_report report) && noexcept {
    out->report = std::move(report);
    out->finish();
  }
  void set_error(sf::runtime_error) && noexcept { std::abort(); }
  void set_error(fl::flow_error error) && noexcept {
    out->rejected = error;
    out->finish();
  }
  void set_error(sf::runtime_flow_failure error) && noexcept {
    out->failure = error.kind;
    out->report = std::move(error.report);
    out->finish();
  }
  void set_stopped() && noexcept {
    out->stopped = true;
    out->finish();
  }
};

template <class S, class R>
concept connects = requires(S &&source, R receiver) {
  ex::connect(std::forward<S>(source), std::move(receiver));
};

struct foreign_sink : flow_sink {
  struct foreign_token : sf::never_stop_token {};
  struct env {
    auto query(sf::get_stop_token_t) const noexcept { return foreign_token{}; }
  };
  auto get_env() const noexcept { return env{}; }
};

namespace dev = sf::runtime_detail;
using lifecycle_event = dev::managed_lifecycle_event;
using lifecycle_clock = std::chrono::steady_clock;

struct managed_tail_log {
  static constexpr auto phases =
      static_cast<std::size_t>(lifecycle_event::tail_complete) + 1;

  struct record {
    std::optional<dev::managed_lifecycle_identity> identity;
    std::array<std::optional<lifecycle_clock::time_point>, phases> time{};
    bool slot_occupied_on_return{};
    auto at(lifecycle_event phase) const noexcept
        -> std::optional<lifecycle_clock::time_point> const & {
      return time[static_cast<std::size_t>(phase)];
    }
  };

  sf::runtime *runtime{};
  std::uint64_t generation{};
  dev::managed_tail_counter tails;
  std::array<record, 24> rows{};
  std::binary_semaphore returned{0};
  std::binary_semaphore retire{0};
  bool hold_retirement{};

  static void publish(void *context,
                      dev::managed_lifecycle_identity identity) noexcept {
    auto &self = *static_cast<managed_tail_log *>(context);
    auto &row = self.rows[self.tails.count()];
    check(row.identity == identity);
    check(row.at(lifecycle_event::tail_complete).has_value());
    self.tails.publish();
  }

  static void trace(void *context, dev::managed_lifecycle_identity identity,
                    lifecycle_event phase,
                    lifecycle_clock::time_point time) noexcept {
    auto &self = *static_cast<managed_tail_log *>(context);
    const auto index = self.tails.count();
    check(index < self.rows.size());
    check(identity.generation == self.generation);
    auto &row = self.rows[index];
    auto &point = row.time[static_cast<std::size_t>(phase)];
    check(!point && (!row.identity || row.identity == identity));
    row.identity = identity;
    point = time;
    if (phase == lifecycle_event::delivery_return) {
      const auto metrics = self.runtime->metrics();
      row.slot_occupied_on_return = metrics.managed_slot_occupied;
      if (self.hold_retirement) {
        self.returned.release();
        check(self.retire.try_acquire_for(5s));
      }
    }
  }

  dev::managed_lifecycle_probe probe{this, &publish, &trace};

  void install(sf::runtime &owner) noexcept {
    runtime = &owner;
    generation = dev::observe_managed_lifecycle(owner, probe);
  }

  void check_pending(std::uint64_t index) const noexcept {
    using enum lifecycle_event;
    check(tails.count() == index);
    check(!rows[index].at(delivery_return) && !rows[index].at(tail_complete));
    check(!tails.wait_until(index + 1, lifecycle_clock::now()));
  }

  void check_completed(std::uint64_t index, fl::flow_handle handle,
                       bool sender) const noexcept {
    using enum lifecycle_event;
    check(tails.wait_until(index + 1, lifecycle_clock::now() + 5s));
    const auto &row = rows[index];
    check(row.identity && row.identity->flow == handle);
    const auto before = [&](lifecycle_event from, lifecycle_event to) {
      check(row.at(from) && row.at(to) && *row.at(from) <= *row.at(to));
    };
    before(handoff, delivery_enter);
    before(delivery_enter, delivery_return);
    before(delivery_return, tail_complete);
    if (sender) {
      before(handoff, capture_begin);
      before(capture_begin, capture_end);
      before(capture_end, slot_released);
      before(slot_released, delivery_enter);
    } else {
      check(!row.at(capture_begin) && !row.at(capture_end) &&
            row.slot_occupied_on_return);
      before(delivery_return, slot_released);
      before(slot_released, tail_complete);
    }
  }
};

struct flow_tail_fixture {
  std::binary_semaphore entered{0};
  std::binary_semaphore resume{0};
  std::binary_semaphore quiescent{0};
  std::atomic<unsigned> quiescence_calls{};

  struct observer {
    using receiver_concept = ex::receiver_t;
    flow_tail_fixture &fixture;
    void set_value() && noexcept {
      check(fixture.quiescence_calls.fetch_add(1) == 0);
      fixture.quiescent.release();
    }
    void set_error(sf::runtime_error) && noexcept { check(false); }
  };
};

void exercise_sender_shutdown_tail(sf::runtime &runtime,
                                   sf::runtime_flow_submission_view view,
                                   bool owned, managed_tail_log &log) {
  flow_tail_fixture fixture;
  const auto pending_tail = log.tails.count();
  fl::flow_handle identity;
  flow_sink::result child;
  auto observer = ex::connect(runtime.when_quiescent(),
                              flow_tail_fixture::observer{fixture});
  ex::start(observer);
  auto chain = runtime.submit_flow(view) |
               ex::let_value([&](sf::runtime_flow_report &report) noexcept {
                 check(report.nodes().size() == 1 &&
                       !runtime.metrics().managed_slot_occupied);
                 check(runtime.join() == sf::runtime_join::would_deadlock);
                 identity = report.identity;
                 fixture.entered.release();
                 check(fixture.resume.try_acquire_for(5s),
                       "coordinator did not release sender completion");
                 return runtime.submit_flow(view);
               });
  constexpr auto needs =
      *ex::static_connection_requirements<decltype(chain), flow_sink>();
  alignas(needs.alignment) std::array<std::byte, needs.bytes> bytes{};
  ex::static_operation_storage storage{bytes};
  auto op = ex::try_prepare_static_connection(storage, std::move(chain),
                                              flow_sink{&child});
  check(op.has_value());

  // Test-only latch: applications must not block the I/O owner.
  std::thread coordinator([&] {
    check(fixture.entered.try_acquire_for(5s),
          "sender completion did not enter");
    log.check_pending(pending_tail);
    runtime.request_shutdown(sf::shutdown_mode::drain);
    const auto pending = runtime.shutdown_status();
    check(pending.requested && !pending.execution_quiescent &&
          !pending.managed_slot_occupied &&
          pending.last_io_obligation ==
              sf::runtime_io_shutdown_obligation::application_callback);
    check(!fixture.quiescent.try_acquire_for(10ms),
          "quiescence arrived during detached sender delivery");
    check(fixture.quiescence_calls.load() == 0,
          "quiescence observer ran during detached sender delivery");
    fixture.resume.release();
  });
  ex::start(*op);
  if (owned) {
    check(child.done.try_acquire_for(5s), "child rejection did not arrive");
  } else {
    drive_to_retirement(runtime);
  }
  coordinator.join();
  log.check_completed(pending_tail, identity, true);
  check(fixture.quiescent.try_acquire_for(5s),
        "quiescence did not arrive after sender return");
  check(child.calls == 1 && child.rejected == fl::flow_error::roots_sealed &&
        fixture.quiescence_calls.load() == 1);
  // The notification is published before its callback returns. Keep fixture
  // storage alive until the owned I/O lane has returned from that callback.
  if (owned)
    check(runtime.join() == sf::runtime_join::joined);
}

void exercise_callback_tail(sf::runtime &runtime,
                            sf::runtime_flow_submission_view view, bool owned,
                            managed_tail_log &log) {
  // Two batch fences with the last tail deliberately held after notification.
  log.hold_retirement = true;
  for (std::uint64_t index = 0; index != 2; ++index) {
    flow_tail_fixture fixture;
    const auto accepted = runtime.try_submit(
        view.plan, view.stages, view.files,
        {&fixture, +[](void *context, sf::runtime_flow_result result) noexcept {
           auto &fixture = *static_cast<flow_tail_fixture *>(context);
           check(result.nodes.size() == 1 &&
                 result.nodes[0].outcome == fl::outcome::success);
           fixture.entered.release();
           check(fixture.resume.try_acquire_for(5s));
         }});
    check(accepted.has_value());
    std::thread coordinator([&] {
      check(fixture.entered.try_acquire_for(5s));
      check(runtime.metrics().managed_slot_occupied);
      log.check_pending(index);
      fixture.resume.release();
      check(log.returned.try_acquire_for(5s));
      check(log.rows[index].at(lifecycle_event::delivery_return) &&
            !log.rows[index].at(lifecycle_event::tail_complete) &&
            !log.tails.wait_until(index + 1, lifecycle_clock::now()));
      log.retire.release();
    });
    if (!owned) {
      const auto limit = lifecycle_clock::now() + 5s;
      while (log.tails.count() == index) {
        check(lifecycle_clock::now() < limit);
        static_cast<void>(runtime.drive(sf::runtime_lane::io, 1));
        static_cast<void>(runtime.drive(sf::runtime_lane::cpu, 1));
      }
    }
    coordinator.join();
    log.check_completed(index, *accepted, false);
    check(!runtime.metrics().managed_slot_occupied);
  }
  log.hold_retirement = false;
}

void exercise_sender(sf::runtime &runtime, bool owned,
                     sf::memory::root_account &root,
                     sf::memory::reserve_request output,
                     sf::runtime_flow_report &saved,
                     sf::runtime_flow_report &copied, managed_tail_log &log) {
  unsigned runs{};
  const std::array nodes{fl::node{control_route, {}}};
  const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
      &runs, +[](void *ctx, fl::node_id, fl::stage const &) noexcept {
        ++*static_cast<unsigned *>(ctx);
        return fl::outcome::success;
      }}};
  const sf::runtime_flow_submission_view view{{nodes, {}, {}, {}}, stages};
  exercise_callback_tail(runtime, view, owned, log);
  runs = 0;
  using sender = decltype(runtime.submit_flow(view));
  static_assert(!std::copy_constructible<sender> &&
                !connects<sender &, flow_sink>);
  static_assert(!connects<sender, foreign_sink>);
  static_assert(std::is_nothrow_copy_constructible_v<sf::runtime_flow_failure>);
  if (owned) {
    flow_sink::result early;
    using op =
        decltype(ex::connect(runtime.submit_flow(view), flow_sink{&early}));
    static_assert(!std::move_constructible<op>);
    alignas(op) std::byte bytes[sizeof(op)];
    auto *active = ::new (bytes)
        op(ex::connect(runtime.submit_flow(view), flow_sink{&early}));
    early.operation = active;
    early.destroy = [](void *p) noexcept {
      std::destroy_at(static_cast<op *>(p));
    };
    early_delivery = &early.done;
    ex::start(*active);
    check(!early_delivery && early.calls == 1 &&
          early.report.nodes().size() == 1);
    log.check_completed(2, early.report.identity, true);
    exercise_sender_shutdown_tail(runtime, view, true, log);
    return;
  }
  auto drive = [&](flow_sink::result &out) {
    while (!out.calls) {
      static_cast<void>(runtime.drive(sf::runtime_lane::io, 1));
      static_cast<void>(runtime.drive(sf::runtime_lane::cpu, 1));
    }
  };
  auto offers = runtime.metrics().offers.offered;
  const int fd = ::memfd_create("pipe", MFD_CLOEXEC);
  auto file = sf::runtime_file::inspect(fd);
  check(file.has_value());
  auto request = view;
  request.files = std::span{&*file, 1};
  const auto before = allocations.load();
  flow_sink::result stopped;
  sf::inplace_stop_source stop;
  stop.request_stop();
  {
    auto unused =
        ex::connect(runtime.submit_flow(request), flow_sink{&stopped});
    (void)unused;
  }
  const auto start_inline = [](auto source, flow_sink sink) {
    using operation = decltype(ex::connect(std::move(source), sink));
    alignas(operation) std::byte bytes[sizeof(operation)];
    auto *active =
        ::new (bytes) operation(ex::connect(std::move(source), sink));
    sink.out->operation = active;
    sink.out->destroy = [](void *p) noexcept {
      std::destroy_at(static_cast<operation *>(p));
    };
    ex::start(*active);
    check(sink.out->calls == 1);
  };
  start_inline(runtime.submit_flow(request),
               flow_sink{&stopped, stop.get_token()});
  check(stopped.stopped && !runs && log.tails.count() == 2 &&
        runtime.metrics().offers.offered == offers &&
        !runtime.metrics().managed_slot_occupied && ::fcntl(fd, F_GETFD) >= 0);
  flow_sink::result invalid;
  auto bad = request;
  bad.stages = {};
  start_inline(runtime.submit_flow(bad), flow_sink{&invalid});
  check(invalid.rejected == fl::flow_error::invalid_description && !runs &&
        log.tails.count() == 2);
  flow_sink::result first, busy;
  auto start = ex::connect(runtime.submit_flow(view), flow_sink{&first});
  ex::start(start);
  auto second = ex::connect(runtime.submit_flow(request), flow_sink{&busy});
  ex::start(second);
  check(busy.rejected == fl::flow_error::frontier_exhausted && !runs &&
        ::fcntl(fd, F_GETFD) >= 0 &&
        runtime.metrics().offers.offered == offers + 3);
  drive(first);
  check(first.report.nodes().size() == 1 && runs == 1 &&
        allocations.load() == before);

  sf::inplace_stop_source cancel;
  flow_sink::result cancelled;
  using cancelled_operation = decltype(ex::connect(
      runtime.submit_flow(request), flow_sink{&cancelled, cancel.get_token()}));
  alignas(cancelled_operation)
      std::byte cancelled_bytes[sizeof(cancelled_operation)];
  auto *pending = ::new (cancelled_bytes) cancelled_operation(ex::connect(
      runtime.submit_flow(request), flow_sink{&cancelled, cancel.get_token()}));
  cancelled.operation = pending;
  cancelled.destroy = [](void *p) noexcept {
    std::destroy_at(static_cast<cancelled_operation *>(p));
  };
  ex::start(*pending);
  cancel.request_stop();
  drive(cancelled);
  log.check_completed(3, cancelled.report.identity, true);
  check(cancelled.calls == 1 &&
        cancelled.failure == sf::runtime_flow_failure_kind::cancelled &&
        cancelled.report.nodes().size() == 1 &&
        cancelled.report.nodes()[0].outcome == fl::outcome::stopped &&
        cancelled.report.file_close_errors().size() == 1 &&
        !cancelled.report.file_close_errors()[0] && ::fcntl(fd, F_GETFD) < 0 &&
        errno == EBADF);

  // The control task has published success; a later stop must not erase it.
  bool task_finished{};
  const std::array<sf::runtime_stage, 1> late_stages{sf::runtime_task_stage{
      &task_finished, +[](void *ctx, fl::node_id, fl::stage const &) noexcept {
        *static_cast<bool *>(ctx) = true;
        return fl::outcome::success;
      }}};
  sf::inplace_stop_source late_stop;
  flow_sink::result late_result;
  const sf::runtime_flow_submission_view late_view{{nodes, {}, {}, {}},
                                                   late_stages};
  auto late = ex::connect(runtime.submit_flow(late_view),
                          flow_sink{&late_result, late_stop.get_token()});
  ex::start(late);
  check(runtime.drive(sf::runtime_lane::io, 1) ==
        sf::runtime_progress::progress);
  check(task_finished && !late_result.calls);
  late_stop.request_stop();
  drive(late_result);
  check(late_result.calls == 1 && !late_result.stopped &&
        !late_result.failure && !late_result.rejected &&
        late_result.report.nodes().size() == 1 &&
        late_result.report.nodes()[0].outcome == fl::outcome::success);

  std::array<fl::node, 16> large;
  large.fill(nodes.front());
  std::array<sf::runtime_stage, 16> actions;
  actions.fill(stages.front());
  flow_sink::result maximum;
  auto full = ex::connect(runtime.submit_flow({{large, {}, {}, {}}, actions}),
                          flow_sink{&maximum});
  ex::start(full);
  drive(maximum);
  check(maximum.report.nodes().size() == large.size() && runs == 17);

  alignas(64) std::array<std::byte, 64> bytes{};
  sf::memory::unit_slot unit{root};
  const std::array promises{sf::memory::reserve_request{&unit, bytes, 64, 64},
                            output};
  const std::array ranges{fl::access{1, 0, 64, read_write}};
  const std::array producing{fl::node{control_route, ranges}};
  const sf::runtime_flow_submission_view produce{{producing, {}, {}, promises},
                                                 stages};
  auto work =
      ex::when_all(runtime.submit_flow(produce), ex::just()) |
      ex::then([](sf::runtime_flow_report report) noexcept {
        auto copy = report;
        check(copy.future().data() != report.future().data() &&
              !copy.future()[0] &&
              copy.future()[1].identity() == report.future()[1].identity());
        return copy;
      }) |
      ex::continues_on(runtime.io_scheduler());
  flow_sink::result transitioned;
  constexpr auto size =
      *ex::static_connection_requirements<decltype(work), flow_sink>();
  alignas(size.alignment) std::array<std::byte, size.bytes> arena{};
  ex::static_operation_storage store{arena};
  auto scheduled = ex::try_prepare_static_connection(store, std::move(work),
                                                     flow_sink{&transitioned});
  check(scheduled.has_value());
  ex::start(*scheduled);
  drive(transitioned);
  saved = std::move(transitioned.report);
  check(saved.future().size() == 2 && saved.future()[1]);
  scheduled->reset();
  const auto saved_identity = saved.identity;
  const auto saved_lease_identity = saved.future()[1].identity();
  auto writable = saved.future()[1].writable_bytes();
  check(writable.has_value());
  // Write a sentinel after capture to check retained data and ownership.
  std::ranges::fill(*writable, std::byte{0x5a});
  copied = saved;
  check(copied.nodes().data() != saved.nodes().data() &&
        copied.future().data() != saved.future().data() &&
        copied.future()[1].identity() == saved_lease_identity &&
        root.try_usage()->retained == 64 && root.try_usage()->reserved == 0);

  auto lease = saved.future()[1];
  const std::array binding{fl::binding{&lease, lease.identity(), &lease}};
  const std::array transfer{
      fl::access{0, 0, 64, read_write, fl::lease_ownership::transfer}};
  const std::array bound{fl::node{control_route, transfer}};
  sf::runtime_flow_submission_view moving{{bound, {}, binding, {}}, stages};
  flow_sink::result no_transfer;
  {
    auto unused =
        ex::connect(runtime.submit_flow(moving), flow_sink{&no_transfer});
    (void)unused;
  }
  moving.stages = {};
  auto refused =
      ex::connect(runtime.submit_flow(moving), flow_sink{&no_transfer});
  ex::start(refused);
  check(lease && no_transfer.rejected == fl::flow_error::invalid_description);

  const std::array failures{nodes[0], nodes[0], nodes[0]};
  const std::array edges{fl::edge{0, 1},
                         fl::edge{0, 2, fl::dependency::after_terminal}};
  const std::array<sf::runtime_stage, 3> tasks{
      sf::runtime_task_stage{
          nullptr,
          +[](void *, fl::node_id, fl::stage const &) noexcept {
            return fl::outcome::failed;
          }},
      stages[0], stages[0]};
  flow_sink::result failed;
  auto failing =
      ex::connect(runtime.submit_flow({{failures, edges, {}, {}}, tasks}),
                  flow_sink{&failed});
  ex::start(failing);
  drive(failed);
  check(failed.failure == sf::runtime_flow_failure_kind::failed &&
        failed.report.nodes()[0].outcome == fl::outcome::failed &&
        failed.report.nodes()[1].outcome == fl::outcome::stopped &&
        failed.report.nodes()[2].outcome == fl::outcome::success);

  {
    flow_sink::result child;
    const auto parent_tail = log.tails.count();
    fl::flow_handle first_id;
    auto chain = runtime.submit_flow(view) |
                 ex::let_value([&](sf::runtime_flow_report &report) noexcept {
                   first_id = report.identity;
                   check(!runtime.metrics().managed_slot_occupied &&
                         report.nodes().size() == 1);
                   return runtime.submit_flow(view);
                 });
    constexpr auto needs =
        *ex::static_connection_requirements<decltype(chain), flow_sink>();
    alignas(needs.alignment) std::array<std::byte, needs.bytes> bytes{};
    ex::static_operation_storage storage{bytes};
    auto op = ex::try_prepare_static_connection(storage, std::move(chain),
                                                flow_sink{&child});
    check(op.has_value());
    ex::start(*op);
    drive(child);
    check(child.report.nodes().size() == 1 &&
          child.report.identity != first_id);
    const auto &parent = log.rows[parent_tail];
    const auto &next = log.rows[parent_tail + 1];
    check(log.tails.count() == parent_tail + 2 && parent.identity &&
          next.identity && parent.identity->flow == first_id &&
          next.identity->flow == child.report.identity &&
          parent.identity->offer < next.identity->offer &&
          parent.slot_occupied_on_return &&
          parent.at(lifecycle_event::tail_complete) <=
              next.at(lifecycle_event::handoff));
  }
  exercise_sender_shutdown_tail(runtime, view, false, log);
  check(runs == 22);
  // Both reports from A survive the failing graph and the sequential B roots.
  check(saved.identity == saved_identity && copied.identity == saved_identity &&
        saved.future()[1].identity() == saved_lease_identity &&
        copied.future()[1].identity() == saved_lease_identity &&
        copied.nodes()[0].outcome == fl::outcome::success &&
        std::ranges::all_of(
            copied.future()[1].bytes(),
            [](std::byte value) { return value == std::byte{0x5a}; }) &&
        root.try_usage()->retained == 64 && root.try_usage()->reserved == 0);
}

int parallel_managed_flight(int cpu, std::string_view name) {
  using scenario = parallel_flow_observations::scenario;
  auto test = scenario::join;
  if (name == "parallel-failure-owned")
    test = scenario::failure;
  else if (name == "parallel-cancel-owned")
    test = scenario::cancel;
  else if (name == "parallel-shutdown-owned")
    test = scenario::shutdown;
  else if (name == "parallel-mixed-owned")
    test = scenario::mixed;

  sf::memory::root_account root;
  sf::memory::reclamation_domain reclamation;
  check(root.configure(192, 64, 3).has_value());
  check(reclamation.start({0, 1}).has_value());
  sf::runtime_control control;
  std::array cpus{cpu, cpu};
  sf::runtime_config config{
      .agent_mode = sf::runtime_agent_mode::runtime_owned,
      .cpu = cpu,
      .authorized_threads = 4,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control,
      .cpu_policy = sf::runtime_cpu_policy::one_worker_per_core,
      .allowed_worker_cpus = cpus};
  cpu_set_t permitted{};
  check(::sched_getaffinity(0, sizeof(permitted), &permitted) == 0);
  const auto layout = [&]() -> std::optional<sf::runtime_layout> {
    if (name == "parallel-bitmap-caller" || name == "parallel-pipe-caller") {
      config.agent_mode = sf::runtime_agent_mode::caller_driven;
      config.authorized_threads = 0;
      config.cpu_policy = sf::runtime_config{}.cpu_policy;
      config.allowed_worker_cpus = {};
      const auto requirements = sf::runtime_requirements(config);
      check(requirements.has_value());
      return *requirements;
    }
    for (int other = 0; other != CPU_SETSIZE; ++other) {
      if (other == cpu || !CPU_ISSET(other, &permitted))
        continue;

      cpus[1] = other;
      if (auto requirements = sf::runtime_requirements(config))
        return *requirements;
    }
    return {};
  }();
  if (!layout) {
    check(reclamation.finish().has_value());
    return 77;
  }

  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment, layout->bytes) == 0);
  std::unique_ptr<void, decltype(&std::free)> backing{allocation, &std::free};
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes};
  managed_tail_log log;
  auto owner = sf::make_runtime(config);
  if (!owner) {
    const auto error = owner.error();
    check(error.cause == sf::initialization_failure::unsupported ||
          (error.cause == sf::initialization_failure::native_failure &&
           (error.native_status == EPERM || error.native_status == EACCES ||
            error.native_status == ENOSYS)));
    check(reclamation.finish().has_value());
    return 77;
  }
  auto &runtime = **owner;
  if (name.starts_with("parallel-pipe-")) {
    log.install(runtime);
    alignas(64) std::array<std::byte, 64> bytes{};
    sf::memory::unit_slot unit{root};
    sf::runtime_flow_report saved, copied;
    exercise_sender(runtime, name.ends_with("owned"), root,
                    {&unit, bytes, 64, 64}, saved, copied, log);
    auto late = runtime.submit_flow({{{}, {}, {}, {}}, {}});

    if (name.ends_with("caller"))
      drive_to_retirement(runtime);
    check(runtime.join() == sf::runtime_join::joined);
    owner = std::unexpected(sf::initialization_error{});
    flow_sink::result closed;
    auto detached = ex::connect(std::move(late), flow_sink{&closed});
    ex::start(detached);
    check(closed.rejected == fl::flow_error::roots_sealed);
    if (name.ends_with("caller")) {
      check(saved.future()[1].bytes().data() == bytes.data() &&
            saved.nodes().size() == 1 && copied.nodes().size() == 1 &&
            saved.identity == copied.identity &&
            saved.future()[1].identity() == copied.future()[1].identity());
      saved.future()[1].reset();
      check(
          !unit.idle() && root.try_usage()->retained == 64 &&
          copied.future()[1].bytes().data() == bytes.data() &&
          std::ranges::all_of(copied.future()[1].bytes(), [](std::byte value) {
            return value == std::byte{0x5a};
          }));
      copied.future()[1].reset();
      check(unit.idle() && root.try_usage()->retained == 0 &&
            root.try_usage()->reserved == 0);
    }
    check(reclamation.finish().has_value());
    return 0;
  }
  if (name == "parallel-bitmap-caller") {
    exercise_dispatch_failure(runtime, root);
    exercise_completion_bitmap(runtime);
    runtime.request_shutdown(sf::shutdown_mode::drain);
    drive_to_retirement(runtime);
    check(runtime.join() == sf::runtime_join::joined);
    owner = std::unexpected(sf::initialization_error{});
    check(control.idle() && reclamation.finish().has_value());
    return 0;
  }
  parallel_flow_observations seen{test};
  sf::inplace_stop_source stop;
  const auto finish = seen.completion();
  const auto drain = [&] {
    runtime.request_shutdown(sf::shutdown_mode::drain);
    check(runtime.join() == sf::runtime_join::joined);
  };

  if (test == scenario::mixed) {
    const int fd = ::memfd_create("parallel input", MFD_CLOEXEC);
    auto file = sf::runtime_file::inspect(fd);
    check(file.has_value());
    alignas(64) std::array<float, 16> input{}, output{}, readback{};
    std::ranges::fill(input, 3.0F);
    check(::pwrite(fd, input.data(), sizeof(input), 0) == sizeof(input));
    sf::memory::unit_slot source{root}, target{root}, read_target{root};
    const std::array promises{
        sf::memory::reserve_request{
            &source, std::as_writable_bytes(std::span{input}), 64, 64},
        sf::memory::reserve_request{
            &target, std::as_writable_bytes(std::span{output}), 64, 64},
        sf::memory::reserve_request{
            &read_target, std::as_writable_bytes(std::span{readback}), 64, 64}};
    const std::array vector_ranges{fl::access{0, 0, 64, read_only},
                                   fl::access{1, 0, 64, read_write}};
    const std::array file_range{fl::access{2, 0, 64, read_write}};
    const std::array nodes{
        fl::node{cpu_route, {}}, fl::node{cpu_route, vector_ranges},
        fl::node{io_route, file_range}, fl::node{control_route, {}},
        fl::node{control_route, {}}};
    const std::array edges{fl::edge{1, 3}, fl::edge{2, 3}, fl::edge{0, 4},
                           fl::edge{3, 4}};
    auto certificate = sf::cpu::register_kernel(runtime.vector_scheduler(), {});
    check(certificate.has_value());
    const sf::runtime_vector_stage vector{*certificate, 0, 1, {}, {2.0F, 1.0F}};
    const sf::runtime_file_stage read{sf::runtime_file_action::read_exactly, 0,
                                      0};
    const auto release_independent =
        +[](void *context, fl::node_id, fl::stage const &) noexcept {
          auto &seen = *static_cast<parallel_flow_observations *>(context);
          seen.independent.release();
          return fl::outcome::success;
        };
    const auto verify_task =
        +[](void *context, fl::node_id, fl::stage const &) noexcept {
          auto &seen = *static_cast<parallel_flow_observations *>(context);
          check(seen.products[0] == 6);
          return fl::outcome::success;
        };
    const std::array<sf::runtime_stage, 5> stages{
        seen.task(), vector, read,
        sf::runtime_task_stage{&seen, release_independent},
        sf::runtime_task_stage{&seen, verify_task}};
    const fl::description plan{nodes, edges, {}, promises};
    const std::array files{*file};
    const auto accepted = runtime.try_submit(plan, stages, files, finish);
    check(accepted.has_value());
    check(seen.entered.try_acquire_for(5s));
    check(seen.independent.try_acquire_for(5s));
    seen.resume.release();
    check(seen.delivered.try_acquire_for(5s));
    drain();
    check(std::ranges::all_of(seen.results, [](auto const &node) {
      return node.outcome == fl::outcome::success;
    }));
    check(std::ranges::all_of(output, [](float value) { return value == 7; }));
    check(readback == input);
    check(::fcntl(fd, F_GETFD) < 0 && errno == EBADF);
  } else {
    // The successful join reuses a CPU execution slot after both branch
    // results have been consumed. The callback validates both payloads.
    const auto join_route = test == scenario::join ? cpu_route : control_route;
    const std::array nodes{
        fl::node{control_route, {}}, fl::node{cpu_route, {}},
        fl::node{cpu_route, {}}, fl::node{join_route, {}},
        fl::node{control_route, {}, fl::stage_kind::cleanup}};
    const std::array edges{fl::edge{0, 1}, fl::edge{0, 2}, fl::edge{1, 3},
                           fl::edge{2, 3},
                           fl::edge{2, 4, fl::dependency::after_terminal}};
    const auto fork = +[](void *, fl::node_id, fl::stage const &) noexcept {
      return fl::outcome::success;
    };
    const auto join =
        +[](void *context, fl::node_id, fl::stage const &) noexcept {
          auto &seen = *static_cast<parallel_flow_observations *>(context);
          check(seen.products[0] * seen.products[1] == 56);
          ++seen.joined;
          return fl::outcome::success;
        };
    const auto cleanup =
        +[](void *context, fl::node_id, fl::stage const &) noexcept {
          auto &seen = *static_cast<parallel_flow_observations *>(context);
          ++seen.cleaned;
          return fl::outcome::success;
        };
    const std::array<sf::runtime_stage, 5> stages{
        sf::runtime_task_stage{nullptr, fork}, seen.task(), seen.task(),
        sf::runtime_task_stage{&seen, join},
        sf::runtime_task_stage{&seen, cleanup}};
    const fl::description plan{nodes, edges, {}, {}};
    const auto token = stop.get_token();
    const auto accepted = runtime.try_submit(plan, stages, {}, finish, token);
    check(accepted.has_value());
    check(seen.entered.try_acquire_for(5s) && seen.entered.try_acquire_for(5s));
    if (test == scenario::cancel)
      stop.request_stop();
    else if (test == scenario::shutdown)
      runtime.request_shutdown(sf::shutdown_mode::cancel);
    else
      seen.resume.release(test == scenario::join ? 2 : 1);
    check(seen.delivered.try_acquire_for(5s));
    using enum fl::outcome;
    const auto right = test == scenario::join ? success : stopped;
    auto left = right;
    if (test == scenario::failure)
      left = failed;
    else if (test == scenario::shutdown)
      left = success;
    check(seen.results[1].outcome == left && seen.results[2].outcome == right &&
          seen.results[3].outcome == right && seen.cleaned == 1 &&
          seen.joined == static_cast<unsigned>(test == scenario::join));
    drain();
    if (test == scenario::join) {
      constexpr auto lane = sf::runtime_trace_lane::cpu;
      std::array<sf::runtime_trace_event, 12> events{};
      const auto count = runtime.drain_trace(lane, events);
      const auto metrics = runtime.metrics();
      const auto lost = metrics.trace_losses[static_cast<std::size_t>(lane)];
      check(count + lost == events.size());
      std::array<unsigned, 3> transitions{};
      for (auto const &event : std::span{events}.first(count)) {
        check(event.flow == *accepted && event.node >= 1 && event.node <= 3);
        const auto first = sf::runtime_transition::admission_eligible;
        const auto last = sf::runtime_transition::execution_ended;
        check(event.transition >= first && event.transition <= last);
        const auto bit = 1U << (static_cast<unsigned>(event.transition) -
                                static_cast<unsigned>(first));
        auto &seen = transitions[*event.node - 1];
        check((seen & bit) == 0);
        seen |= bit;
      }
    }
  }

  check(seen.deliveries == 1);
  owner = std::unexpected(sf::initialization_error{});
  check(control.idle() && reclamation.finish().has_value());
  return 0;
}

struct managed_quiescence_receiver {
  using receiver_concept = ex::receiver_t;
  const managed_observations &flow;
  fl::flow_handle accepted;
  int input;
  int output;
  unsigned &notifications;

  void set_value() && noexcept {
    check(++notifications == 1, "quiescence: duplicate terminal");
    check(flow.deliveries == 1 && flow.identity == accepted,
          "quiescence: accepted flow has not delivered");
    const auto retired = flow.runtime->metrics();
    check(retired.offers.delivered == 1 && !retired.offers.unfinished &&
              retired.active_flows == 0 && !retired.managed_slot_occupied,
          "quiescence: managed flow slot is not retired");
    check(retired.device.operations == 0 && retired.device.bytes == 0,
          "quiescence: device permits or bytes are still held");
    check(::fcntl(input, F_GETFD) < 0 && errno == EBADF,
          "quiescence: owned input descriptor is not closed");
    check(::fcntl(output, F_GETFD) < 0 && errno == EBADF,
          "quiescence: owned output descriptor is not closed");
  }

  void set_error(sf::runtime_error) && noexcept {
    check(false, "quiescence: unexpected observer error");
  }
};

auto submit_shape(sf::runtime &runtime, bool failure, bool expired,
                  std::span<sf::runtime_file const> files,
                  std::span<sf::memory::reserve_request const> future,
                  managed_observations &observed, bool ordered)
    -> std::expected<fl::flow_handle, fl::flow_error> {
  const std::array read_input{fl::access{0, 0, 64, read_write}};
  const std::array write_output{fl::access{1, 0, 64, read_only}};
  const std::array write_input{fl::access{0, 0, 64, read_only}};
  const std::array cleanup_output{fl::access{1, 0, 64, read_write}};
  const sf::runtime_file_stage read{
      sf::runtime_file_action::read_exactly, 0, 0, 0,
      expired ? std::optional{std::chrono::steady_clock::time_point::min()}
              : std::nullopt};
  const sf::runtime_file_stage write{sf::runtime_file_action::write_all, 1, 0};
  const std::array unordered{fl::node{io_route, write_input},
                             fl::node{io_route, write_input}};
  const std::array<sf::runtime_stage, 2> overlapping_writes{write, write};
  const auto conflict =
      runtime.try_submit({unordered, {}, {}, future}, overlapping_writes, files,
                         observed.completion());
  check(!conflict && conflict.error() == fl::flow_error::conflicting_access);
  if (failure) {
    const std::array nodes{
        fl::node{control_route, cleanup_output, fl::stage_kind::cleanup},
        fl::node{io_route, write_input}, fl::node{cpu_route, {}},
        fl::node{io_route, read_input}};
    const std::array edges{fl::edge{3, 1},
                           fl::edge{1, 0, fl::dependency::after_terminal},
                           fl::edge{2, 0}};
    const std::array<sf::runtime_stage, 4> stages{observed.cleanup(), write,
                                                  observed.task(), read};
    return runtime.try_submit({nodes, edges, {}, future}, stages, files,
                              observed.completion());
  }

  auto certificate = sf::cpu::register_kernel(runtime.vector_scheduler(), {});
  check(certificate.has_value());
  const std::array kernel_ranges{fl::access{0, 0, 64, read_only},
                                 fl::access{1, 0, 64, read_write}};
  auto nodes =
      std::array{fl::node{io_route, write_output}, fl::node{control_route, {}},
                 fl::node{cpu_route, kernel_ranges},
                 fl::node{io_route, read_input}, fl::node{cpu_route, {}}};
  auto edges = std::array{fl::edge{3, 2}, fl::edge{2, 0}, fl::edge{0, 1},
                          fl::edge{4, 1}};
  if (ordered) {
    edges.back() = fl::edge{4, 3};
    edges[2].policy = fl::dependency::after_terminal;
    nodes[1].kind = fl::stage_kind::cleanup;
  }
  const std::array<sf::runtime_stage, 5> stages{
      write, observed.cleanup(),
      sf::runtime_vector_stage{*certificate, 0, 1, {}, {2.0F, 1.0F}}, read,
      observed.task()};
  // An incompatible route is rejected with all file/backing ownership intact.
  auto bad_nodes = nodes;
  bad_nodes[4].target.class_id = 1;
  auto bad = runtime.try_submit({bad_nodes, edges, {}, future}, stages, files,
                                observed.completion());
  check(!bad && bad.error() == fl::flow_error::unauthorized_route);
  return runtime.try_submit({nodes, edges, {}, future}, stages, files,
                            observed.completion());
}

struct node_boundary {
  fl::node_id before;
  fl::node_id after;
};

void drive_to_node_boundary(sf::runtime &runtime, fl::flow_handle accepted,
                            node_boundary boundary) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  std::array<sf::runtime_trace_event, sf::runtime_trace_capacity> trace{};
  for (;;) {
    check(std::chrono::steady_clock::now() < deadline);
    // A caller-driven I/O turn stops after publishing readiness, before
    // dispatching the successor.
    for (auto lane : {sf::runtime_lane::cpu, sf::runtime_lane::retirement,
                      sf::runtime_lane::io}) {
      const auto progress = runtime.drive(lane, 1);
      check(progress == sf::runtime_progress::idle ||
            progress == sf::runtime_progress::progress);
    }
    const auto events = std::span{trace}.first(
        runtime.drain_trace(sf::runtime_trace_lane::io, trace));
    bool predecessor_terminal = false;
    bool successor_ready = false;
    for (const auto &event : events) {
      if (event.flow != accepted)
        continue;
      if (event.node == boundary.before &&
          event.transition == sf::runtime_transition::node_terminal) {
        check(event.outcome == fl::outcome::success);
        predecessor_terminal = true;
      }
      if (event.node == boundary.after) {
        check(predecessor_terminal);
        check(event.transition == sf::runtime_transition::dependency_ready);
        successor_ready = true;
      }
    }
    if (predecessor_terminal) {
      check(successor_ready);
      check(runtime.metrics().trace_losses[1] == 0);
      return;
    }
  }
}

void verify_managed_metrics(sf::runtime &runtime,
                            sf::memory::root_account &root,
                            fl::flow_handle handle, bool caller, bool failure,
                            bool expired,
                            sf::runtime_node_result const &read_result) {
  const auto metrics = runtime.metrics();
  const auto total = [](sf::runtime_latency_histogram const &histogram) {
    return std::accumulate(histogram.begin(), histogram.end(), std::uint64_t{});
  };
  const auto rejections =
      (failure ? 2U : 3U) + (caller ? 1 + sf::runtime_trace_capacity * 2 : 0U);
  check(metrics.offers.offered == rejections + 1 &&
        metrics.offers.accepted == 1 && metrics.offers.rejected == rejections &&
        metrics.offers.delivered == 1 && !metrics.offers.unfinished &&
        metrics.offers.validating == 0 &&
        metrics.offers.expired == static_cast<unsigned>(expired));
  check(total(metrics.offers.acceptance_latency) == 1 &&
        total(metrics.offers.rejection_latency) == rejections &&
        total(metrics.offers.offered_to_delivery) == 1 &&
        total(metrics.offers.expiration_latency) ==
            static_cast<unsigned>(expired) &&
        total(metrics.offers.dependency_delay) == (failure ? 3U : 5U) &&
        total(metrics.offers.cpu_queue_delay) == (failure ? 1U : 2U) &&
        !metrics.offers.token_delay &&
        total(metrics.offers.device_service) == (expired   ? 0U
                                                 : failure ? 1U
                                                           : 2U) &&
        total(metrics.offers.callback_retirement) == (failure ? 1U : 2U) &&
        total(metrics.offers.downstream_delivery) == 1);
  check(metrics.active_flows == 0 && !metrics.managed_slot_occupied &&
        metrics.device.operations == 0 && metrics.device.bytes == 0);
  check(metrics.retention && metrics.retention->retained == 128 &&
        metrics.retention->retained == root.try_usage()->retained &&
        metrics.retention->reserved == root.try_usage()->reserved);
  const auto cpu_usage = metrics.cpu.value_or(sf::runtime_cpu_usage{});
  check(metrics.cpu && cpu_usage.active_permits == 0 &&
        cpu_usage.occupied_slots == 0 && cpu_usage.delivering == 0 &&
        std::ranges::all_of(cpu_usage.root_token_credits,
                            [](auto amount) { return amount == 0; }));
  check((cpu_usage.modeled_traffic.read_lines > 0) == !failure);
  const auto &hardware = metrics.hardware;
  check(!hardware.page_faults && !hardware.reclaim_events &&
        !hardware.compaction_events && !hardware.cache_events &&
        !hardware.memory_traffic && !hardware.mapped_bytes &&
        !hardware.resident_bytes && !hardware.pmu_scaling);

  using enum sf::runtime_trace_lane;
  using enum sf::runtime_transition;
  std::array<sf::runtime_trace_event, sf::runtime_trace_capacity> trace{};
  check(runtime.drain_trace(static_cast<sf::runtime_trace_lane>(255), trace) ==
        0);
  check(runtime.drain_trace(submission, {}) == 0);
  const auto count = runtime.drain_trace(submission, std::span{trace}.first(1));
  check(count == 1 && trace.front().transition == offered &&
        trace.front().owner_generation == metrics.owner_generation);
  const auto rest = runtime.drain_trace(submission, trace);
  const auto emitted = 2 * metrics.offers.offered + 2;
  check(rest + 1 == std::min(emitted, sf::runtime_trace_capacity));
  check(metrics.trace_losses[0] == emitted - (rest + 1));
  check(runtime.drain_trace(submission, trace) == 0);
  const auto submissions = std::span{trace}.first(rest);
  const auto admission =
      std::ranges::find(submissions, handle, &sf::runtime_trace_event::flow);
  check(admission != submissions.end() &&
        admission->transition == sf::runtime_transition::accepted);
  const auto offer = admission->offer;

  const auto check_lane = [&](auto lane) {
    auto events = std::span{trace}.first(runtime.drain_trace(lane, trace));
    check(std::ranges::is_sorted(events, {}, &sf::runtime_trace_event::time));
    check(std::ranges::all_of(events, [&](auto const &event) {
      return event.owner_generation == metrics.owner_generation &&
             event.flow == handle && event.offer == offer;
    }));
    return events;
  };
  auto events = check_lane(cpu);
  check(!events.empty() && events.size() == (failure ? 4U : 8U) &&
        events.front().transition == admission_eligible &&
        events.back().transition == execution_ended);
  const auto cpu_nodes = failure ? 1U : 2U;
  sf::runtime_cpu_charge recorded{};
  for (auto const &event : events) {
    check(event.node && event.route == cpu_route);
    check(event.queue_depth > 0 && event.queue_depth <= cpu_nodes);
    if (event.transition != admission_eligible)
      continue;
    recorded.read_lines += event.cpu_charge.read_lines;
    recorded.write_work += event.cpu_charge.write_work;
    recorded.irregular_accesses += event.cpu_charge.irregular_accesses;
    recorded.prefetch_requests += event.cpu_charge.prefetch_requests;
  }
  check(recorded == cpu_usage.modeled_traffic);
  events = check_lane(io);
  check(events.size() >= 2 && events.back().transition == receiver_delivered &&
        events[events.size() - 2].transition == memory_released);
  unsigned commits = 0;
  for (auto event = events.begin(); event != events.end(); ++event) {
    if (event->transition != native_committed)
      continue;
    ++commits;
    check(event->request && event->request->valid() &&
          event->request->native_id != 0 && event->bytes == 64 && event->node &&
          event->queue_depth == 1);
    check(std::ranges::any_of(std::ranges::subrange(event + 1, events.end()),
                              [&](auto const &result) {
                                return result.transition == native_result &&
                                       result.request == event->request &&
                                       result.native_result ==
                                           (failure ? 0 : 64);
                              }));
  }
  check(commits == (expired ? 0U : failure ? 1U : 2U));
  if (failure) {
    const auto *error = std::get_if<sf::io::io_error>(&read_result.detail);
    const auto terminal = std::ranges::find_if(events, [](auto const &event) {
      return event.node == 3 && event.transition == node_terminal;
    });
    check(error && terminal != events.end() && terminal->request &&
          terminal->request->valid() && terminal->request == error->identity &&
          terminal->file_error ==
              (expired ? std::make_error_code(std::errc::timed_out)
                       : sf::io::make_error_code(
                             sf::io::file_errc::unexpected_eof)));
  }
  check(metrics.trace_losses[1] == 0 && metrics.trace_losses[2] == 0);

  const auto sealed = runtime.try_submit({}, {}, {}, {});
  check(!sealed && sealed.error() == fl::flow_error::roots_sealed);
  check(runtime.drain_trace(submission, trace) == 2 &&
        trace[0].transition == offered && trace[1].transition == rejected &&
        trace[0].offer == trace[1].offer &&
        trace[1].rejection == fl::flow_error::roots_sealed);
  check(runtime.metrics().trace_losses == metrics.trace_losses);
}

struct managed_telemetry {
  sf::runtime_hardware_sampler *sampler{};
  std::size_t mapping_bytes{};
};

void check_managed_hardware(sf::runtime_hardware_metrics const &sample,
                            std::size_t mapping_bytes) {
  check(!sample.cpu_cycles && !sample.pmu_scaling && !sample.cache_events &&
            !sample.cache_misses && !sample.last_level_read_misses &&
            !sample.memory_traffic && !sample.reclaim_events &&
            !sample.compaction_events,
        "telemetry: unavailable PMU/host fields must be absent");
  if (mapping_bytes == 0) {
    check(!sample.page_faults && !sample.minor_page_faults &&
              !sample.major_page_faults && !sample.mapped_bytes &&
              !sample.resident_bytes,
          "telemetry: no sampler must report no sample");
  } else {
    check(sample.page_faults && sample.minor_page_faults &&
              sample.major_page_faults &&
              *sample.page_faults ==
                  *sample.minor_page_faults + *sample.major_page_faults &&
              sample.mapped_bytes == mapping_bytes &&
              sample.resident_bytes == 0,
          "telemetry: process counts and measured zero must be available");
  }
}

int managed_flight(sf::runtime_agent_mode mode, int cpu, bool failure,
                   bool expired, std::optional<node_boundary> seal_at = {},
                   std::optional<managed_telemetry> telemetry = {}) {
  sf::memory::root_account root;
  sf::memory::reclamation_domain reclamation;
  check(root.configure(128, 64, 2).has_value());
  check(reclamation.start({0, 1}).has_value());
  sf::runtime_control control;
  sf::runtime_config config{
      .agent_mode = mode,
      .cpu = cpu,
      .authorized_threads =
          mode == sf::runtime_agent_mode::runtime_owned ? 3U : 0U,
      .development_probe = !telemetry,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control,
      .hardware_sampler = telemetry ? telemetry->sampler : nullptr};
  const auto layout = sf::runtime_requirements(config);
  check(layout && layout->managed_frontier.nodes >= 5);
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment,
                         std::max(layout->bytes, layout->control_bytes) + 1) ==
        0);
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes + 1};
  const auto heap_before = allocations.load();
  // Use ordinary capability startup for the telemetry cases. The older
  // scenarios separately exercise the development probe and rollback path.
  auto runtime = telemetry ? sf::make_runtime(config) : verify_startup(config);
  if (telemetry)
    check(runtime.has_value(), "telemetry: capability-only startup failed");
  if (!runtime) {
    std::free(allocation);
    check(reclamation.finish().has_value());
    return 77;
  }
  const int input = ::memfd_create("managed input", MFD_CLOEXEC);
  const int output = ::memfd_create("managed output", MFD_CLOEXEC);
  const int result_fd = ::dup(output);
  check(input >= 0 && output >= 0 && result_fd >= 0);
  auto source = sf::runtime_file::inspect(input);
  auto destination = sf::runtime_file::inspect(output);
  check(source && destination);
  const std::array files{*source, *destination};
  std::array<float, 16> values{};
  for (std::size_t n = 0; n != values.size(); ++n)
    values[n] = static_cast<float>(n);
  if (!failure)
    check(::pwrite(input, values.data(), sizeof(values), 0) == sizeof(values));
  alignas(64) std::array<float, 16> read_buffer{};
  alignas(64) std::array<float, 16> output_buffer{};
  sf::memory::unit_slot read_unit{root};
  sf::memory::unit_slot output_unit{root};
  const std::array promises{
      sf::memory::reserve_request{
          &read_unit, std::as_writable_bytes(std::span{read_buffer}), 64, 64},
      sf::memory::reserve_request{
          &output_unit, std::as_writable_bytes(std::span{output_buffer}), 64,
          64}};
  managed_observations observed{};
  observed.runtime = &**runtime;
  observed.cpu = cpu;
  const bool caller = mode == sf::runtime_agent_mode::caller_driven;
  observed.caller_driven = caller;
  const bool observe_quiescence = seal_at.has_value() || telemetry.has_value();
  auto accepted = submit_shape(**runtime, failure, expired, files, promises,
                               observed, observe_quiescence);
  check(accepted.has_value());
  if (telemetry) {
    const auto pending = (*runtime)->metrics();
    check(pending.active_flows == 1 && pending.managed_slot_occupied &&
          !pending.prefetch);
    check_managed_hardware(pending.hardware, telemetry->mapping_bytes);
  } else if (caller) {
    const auto pending = (*runtime)->metrics();
    const auto unfinished =
        pending.offers.unfinished.value_or(sf::runtime_unfinished_offer{});
    check(pending.offers.accepted == 1 && pending.offers.unfinished);
    check(unfinished.offer != 0);
    check(pending.active_flows == 1 && pending.managed_slot_occupied);
    check(pending.retention &&
          pending.retention->reserved == root.try_usage()->reserved);
    check(!pending.hardware.page_faults && !pending.hardware.memory_traffic);
    const std::array nodes{fl::node{control_route, {}}};
    const std::array<sf::runtime_stage, 1> stages{observed.cleanup()};
    const auto full = (*runtime)->try_submit({nodes, {}, {}, {}}, stages, {},
                                             observed.completion());
    check(!full && full.error() == fl::flow_error::frontier_exhausted);
    // Leave the consumer paused while offers exceed its fixed storage.
    for (std::size_t n = 0; n != sf::runtime_trace_capacity * 2; ++n) {
      const auto rejected = (*runtime)->try_submit({}, {}, {}, {});
      check(!rejected &&
            rejected.error() == fl::flow_error::invalid_description);
    }
    const auto saturated = (*runtime)->metrics();
    check(saturated.trace_losses[0] > 0 && saturated.offers.unfinished &&
          saturated.offers.unfinished->offer == unfinished.offer &&
          saturated.offers.unfinished->age >= unfinished.age &&
          saturated.active_flows == 1);
    if (seal_at) {
      drive_to_node_boundary(**runtime, *accepted, *seal_at);
      check(observed.deliveries == 0 && observed.controls == 0);
      check((*runtime)->metrics().device.operations == 0);
    } else if (!failure) {
      // Check the held device charge between committing the first SQE and
      // retiring its CQE. The trace remains paused during real progress.
      check((*runtime)->drive(sf::runtime_lane::io, 1) ==
            sf::runtime_progress::progress);
      const auto committed = (*runtime)->metrics();
      check(committed.device.operations == 1 && committed.device.bytes == 64);
    }
  }
  {
    (*runtime)->request_shutdown(sf::shutdown_mode::drain);
    unsigned quiescent = 0;
    auto observer =
        ex::connect((*runtime)->when_quiescent(),
                    managed_quiescence_receiver{observed, *accepted, input,
                                                output, quiescent});
    if (observe_quiescence) {
      // These cases drive both the flow and the observer on this coordinator.
      check(caller);
      ex::start(observer);
      check(quiescent == 0,
            "quiescence: completed before the first drain turn");
      check(::fcntl(input, F_GETFD) >= 0 && ::fcntl(output, F_GETFD) >= 0);
    }
    const std::array nodes{fl::node{control_route, {}}};
    const std::array<sf::runtime_stage, 1> stages{observed.cleanup()};
    auto rejected = (*runtime)->try_submit({nodes, {}, {}, {}}, stages, {},
                                           observed.completion());
    check(!rejected && rejected.error() == fl::flow_error::roots_sealed);
    if (caller)
      drive_to_retirement(**runtime);
    check((*runtime)->join() == sf::runtime_join::joined);
    if (observe_quiescence) {
      const auto retired = (*runtime)->metrics();
      check(quiescent == 1, "quiescence: expected one terminal after join");
      check(retired.offers.delivered == 1 && !retired.offers.unfinished &&
            !retired.managed_slot_occupied);
      check(retired.device.operations == 0 && retired.device.bytes == 0);
      check(std::get<sf::io::transfer_result>(observed.nodes[3].detail).bytes ==
            sizeof(values));
    }
  }
  check(observed.identity == *accepted && observed.deliveries == 1 &&
        observed.tasks == 1 && observed.controls == 1);
  check((observed.worker != std::this_thread::get_id()) ==
        (mode == sf::runtime_agent_mode::runtime_owned));
  check(::fcntl(input, F_GETFD) < 0 && errno == EBADF);
  check(::fcntl(output, F_GETFD) < 0 && errno == EBADF);
  if (telemetry) {
    if (telemetry->sampler)
      telemetry->sampler->collect();
    const auto retired = (*runtime)->metrics();
    check(!retired.prefetch);
    check_managed_hardware(retired.hardware, telemetry->mapping_bytes);
    const auto shutdown = (*runtime)->shutdown_status();
    check(shutdown.requested && shutdown.execution_quiescent &&
          !shutdown.callback_retirement_pending);
  } else if (!seal_at) {
    verify_managed_metrics(**runtime, root, *accepted, caller, failure, expired,
                           observed.nodes[3]);
  }
  runtime = std::unexpected(sf::initialization_error{});
  std::free(allocation);
  check(control.idle());
  check(root.try_usage()->retained == 128);
  if (failure) {
    check(observed.nodes[0].outcome == fl::outcome::success);
    check(observed.nodes[1].outcome == fl::outcome::stopped);
    check(observed.nodes[3].outcome == fl::outcome::failed);
    const auto *error =
        std::get_if<sf::io::io_error>(&observed.nodes[3].detail);
    check(error &&
          (expired ? error->stop == sf::io::stop_reason::deadline
                   : error->code == sf::io::make_error_code(
                                        sf::io::file_errc::unexpected_eof)));
    check(::pread(result_fd, values.data(), sizeof(values), 0) == 0);
    check(std::ranges::all_of(observed.output[1].bytes(), [](std::byte byte) {
      return byte == std::byte{0x2a};
    }));
  } else {
    check(std::ranges::all_of(observed.nodes, [](auto const &node) {
      return node.outcome == fl::outcome::success;
    }));
    check(std::get<sf::io::transfer_result>(observed.nodes[0].detail).bytes ==
          64);
    check(::pread(result_fd, values.data(), sizeof(values), 0) ==
          sizeof(values));
    for (std::size_t n = 0; n != values.size(); ++n)
      check(values[n] == static_cast<float>(n) * 2.0F + 1.0F &&
            output_buffer[n] == values[n]);
  }
  for (auto &lease : observed.output)
    lease.reset();
  check(root.try_usage()->retained == 0 && reclamation.finish().has_value());
  check(::close(result_fd) == 0);
  check(allocations.load() == heap_before);
  return 0;
}

int telemetry_flight(int cpu, std::string_view scenario) {
  constexpr auto mode = sf::runtime_agent_mode::caller_driven;
  if (scenario == "telemetry-none")
    return managed_flight(mode, cpu, false, false, {}, managed_telemetry{});

  // An untouched anonymous page has a measured residency of zero. This
  // contrasts with absent samples from a disabled or denied source.
  const auto page = ::sysconf(_SC_PAGESIZE);
  check(page > 0);
  const auto extent = static_cast<std::size_t>(page);
  auto *mapping = ::mmap(nullptr, extent, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  check(mapping != MAP_FAILED);
  unsigned char page_status{};
  sf::runtime_hardware_sampler sampler;
  check(sampler.prepare({.mapping = {static_cast<std::byte *>(mapping), extent},
                         .residency_scratch = {&page_status, 1},
                         .sample_thread_pmu = scenario == "telemetry-denied"}));
  sampler.collect();
  const auto result = managed_flight(mode, cpu, false, false, {},
                                     managed_telemetry{&sampler, extent});
  check(::munmap(mapping, extent) == 0);
  return result;
}

bool perf_available(perf_hw_id event) {
  perf_event_attr attr{};
  attr.type = PERF_TYPE_HARDWARE;
  attr.size = sizeof(attr);
  attr.config = event;
  attr.exclude_kernel = 1;
  attr.exclude_hv = 1;
  const auto fd = static_cast<int>(
      ::syscall(SYS_perf_event_open, &attr, 0, -1, -1, PERF_FLAG_FD_CLOEXEC));
  if (fd < 0)
    return false;
  check(::close(fd) == 0);
  return true;
}

void exercise_submit_producers(sf::runtime &runtime) {
  constexpr auto count = sf::runtime_submission_producers + 2;
  constexpr unsigned attempts = 64;
  std::array<sf::runtime_trace_event, sf::runtime_trace_capacity * count>
      trace{};
  // The coordinator already owns one producer slot from the CPU plan.
  check(runtime.drain_trace(sf::runtime_trace_lane::submission, trace) == 3);
  const auto before = runtime.metrics();
  std::atomic<unsigned> ready{};
  std::atomic<unsigned> stopped{};
  std::atomic<bool> resume{};
  std::array<std::thread, count> producers;
  const auto reject = [&] {
    const auto rejected = runtime.try_submit({}, {}, {}, {});
    check(!rejected && rejected.error() == fl::flow_error::invalid_description);
  };
  for (auto &producer : producers) {
    producer = std::thread([&] {
      for (unsigned n = 0; n != attempts; ++n)
        reject();
      ++ready;
      resume.wait(false);
      for (unsigned n = 0; n != attempts; ++n)
        reject();
      ++stopped;
    });
  }
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (ready.load() != count) {
    check(std::chrono::steady_clock::now() < deadline);
    std::this_thread::yield();
  }
  const auto initial =
      runtime.drain_trace(sf::runtime_trace_lane::submission, trace);
  constexpr auto registered = sf::runtime_submission_producers - 1;
  check(initial == registered * sf::runtime_trace_capacity);
  std::array<std::uint64_t, registered> ids{};
  for (std::size_t n = 0; n != registered; ++n) {
    const auto events = std::span{trace}.subspan(n * sf::runtime_trace_capacity,
                                                 sf::runtime_trace_capacity);
    ids[n] = events.front().producer;
    check(ids[n] && std::ranges::count(ids, ids[n]) == 1);
    for (std::size_t p = 0; p != events.size(); p += 2) {
      check(events[p].producer == ids[n] && events[p + 1].producer == ids[n] &&
            events[p].offer == events[p + 1].offer &&
            events[p].transition == sf::runtime_transition::offered &&
            events[p + 1].transition == sf::runtime_transition::rejected);
    }
  }
  resume.store(true);
  resume.notify_all();
  std::size_t drained = initial;
  while (stopped.load() != count) {
    drained += runtime.drain_trace(sf::runtime_trace_lane::submission, trace);
    check(std::chrono::steady_clock::now() < deadline);
    std::this_thread::yield();
  }
  for (auto &producer : producers)
    producer.join();
  drained += runtime.drain_trace(sf::runtime_trace_lane::submission, trace);
  const auto after = runtime.metrics();
  check(after.offers.offered - before.offers.offered == count * attempts * 2);
  check(after.offers.rejected - before.offers.rejected == count * attempts * 2);
  check(after.trace_losses[0] - before.trace_losses[0] + drained ==
        count * attempts * 4);
  check(after.submission_producer_losses - before.submission_producer_losses ==
        (count - registered) * attempts * 4);
}

int prefetch_flight(sf::runtime_agent_mode mode, int cpu,
                    std::string_view scenario) {
  constexpr auto window_time = 1s;
  constexpr auto regression = 500us;
  using reason = sf::runtime_prefetch_reason;
  sf::memory::root_account root;
  sf::memory::reclamation_domain reclamation;
  check(root.configure(192, 64, 3).has_value());
  check(reclamation.start({0, 1}).has_value());
  sf::runtime_control control;
  const bool caller = mode == sf::runtime_agent_mode::caller_driven;
  const bool rates = scenario.starts_with("prefetch-rates-");
  const bool handoff = scenario.starts_with("prefetch-handoff-");
  const bool lossy = scenario.starts_with("prefetch-handoff-loss-");
  sf::runtime_config config{
      .agent_mode = mode,
      .cpu = cpu,
      .authorized_threads = caller ? 0U : 3U,
      .development_probe = true,
      .storage = {.account = &root, .reclamation = &reclamation},
      .control = &control,
      .adaptive_prefetch = sf::runtime_prefetch_config{
          window_time, 3s, 5s, regression, 500us, 10ms, 3}};
  const auto layout = sf::runtime_requirements(config);
  check(layout.has_value());
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment,
                         std::max(layout->bytes, layout->control_bytes) + 1) ==
        0);
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes + 1};
  auto owner = verify_startup(config);
  if (!owner) {
    std::free(allocation);
    check(reclamation.finish().has_value());
    return 77;
  }
  auto &runtime = **owner;
  const auto heap_after_start = allocations.load();
  bool attribution_correct = true;
  const auto initial = runtime.metrics().prefetch;
  check(initial && initial->last_decision == reason::observing &&
        initial->windows == 0);
  alignas(64) std::array<std::uint32_t, 16> next{};
  alignas(64) std::array<std::uint32_t, 16> starts_at{};
  alignas(64) std::array<std::uint32_t, 16> result{};
  for (std::size_t i = 0; i != next.size(); ++i) {
    next[i] = (i + 1) % next.size();
    starts_at[i] = i;
  }
  sf::memory::unit_slot next_unit{root};
  sf::memory::unit_slot start_unit{root};
  sf::memory::unit_slot out_unit{root};
  const std::array requests{
      sf::memory::reserve_request{
          &next_unit, std::as_writable_bytes(std::span{next}), 64, 64},
      sf::memory::reserve_request{
          &start_unit, std::as_writable_bytes(std::span{starts_at}), 64, 64},
      sf::memory::reserve_request{
          &out_unit, std::as_writable_bytes(std::span{result}), 64, 64}};
  std::array<sf::memory::reservation, requests.size()> reservations{};
  check(root.try_reserve(requests, reservations).has_value());
  std::array retained{reservations[0].materialize(),
                      reservations[1].materialize(),
                      reservations[2].materialize()};
  const std::array leases{fl::binding{&retained[0], retained[0].identity()},
                          fl::binding{&retained[1], retained[1].identity()},
                          fl::binding{&retained[2], retained[2].identity()}};
  const std::array accesses{fl::access{0, 0, 64, read_only},
                            fl::access{1, 0, 32, read_only},
                            fl::access{2, 0, 32, read_write}};
  const std::array nodes{fl::node{cpu_route, accesses}};
  auto kernel = sf::cpu::register_kernel(
      runtime.vector_scheduler(), {.kind = sf::cpu::kernel_kind::probe_u32,
                                   .probe_hops = 2,
                                   .probe_rounds_per_segment = 2,
                                   .prefetch_next = true});
  check(kernel.has_value());
  const std::array<sf::runtime_stage, 1> stages{
      sf::runtime_vector_stage{*kernel, 0, 2, 1}};

  const auto wait_for = [&](bool cpu_progress, auto condition) {
    const auto limit = actual_steady_now() + 2s;
    for (;;) {
      if (condition())
        return;
      check(actual_steady_now() < limit);
      if (caller) {
        static_cast<void>(runtime.drive(sf::runtime_lane::io, 4));
        if (cpu_progress)
          static_cast<void>(runtime.drive(sf::runtime_lane::cpu, 4));
        static_cast<void>(runtime.drive(sf::runtime_lane::retirement, 4));
      }
      std::this_thread::yield();
    }
  };
  std::array<sf::runtime_trace_event, sf::runtime_trace_capacity> trace{};
  unsigned deliveries = 0;
  unsigned probes_delivered = 0;
  unsigned changes = 0;
  unsigned rollback_changes = 0;
  std::uint64_t windows = 0;
  std::chrono::steady_clock::time_point last_memory_release{};
  std::chrono::steady_clock::time_point last_handoff{};
  const auto drain = [&] {
    if (lossy)
      return;
    using enum sf::runtime_trace_lane;
    static_cast<void>(runtime.drain_trace(submission, trace));
    const auto cpu_count = runtime.drain_trace(cpu, trace);
    for (auto const &event : std::span{trace}.first(cpu_count)) {
      check(event.cpu_charge.read_lines == 24 &&
            event.cpu_charge.irregular_accesses == 16 &&
            event.cpu_charge.write_work == 2);
      if (event.transition == sf::runtime_transition::dispatched)
        check(event.cpu_charge.prefetch_requests ==
              (runtime.metrics().prefetch->demand_only ? 0U : 16U));
    }
    const auto io_count = runtime.drain_trace(io, trace);
    for (auto const &event : std::span{trace}.first(io_count)) {
      if (event.transition == sf::runtime_transition::memory_released)
        last_memory_release = event.time;
      if (event.transition == sf::runtime_transition::receiver_delivered)
        last_handoff = event.time;
      if (event.transition != sf::runtime_transition::prefetch_changed)
        continue;
      check(event.owner_generation == runtime.metrics().owner_generation &&
            event.prefetch && event.prefetch->changes == ++changes);
      if (!event.prefetch->demand_only) {
        ++rollback_changes;
        check(event.prefetch->last_change ==
              (rates ? reason::deadline_rate_increased
                     : reason::insufficient_improvement));
      }
    }
  };

  struct blocker {
    std::atomic<bool> entered{};
    std::atomic<bool> release{};
    std::atomic<bool> retired{};
    bool busy{};
  };
  struct blocker_receiver {
    using receiver_concept = ex::receiver_t;
    blocker *state;
    void set_value() && noexcept {
      state->entered.store(true);
      state->release.wait(false);
      state->retired.store(true);
    }
    void set_error(ex::fixed_pool_error error) && noexcept {
      check(error == ex::fixed_pool_error::busy);
      state->busy = true;
    }
    void set_stopped() && noexcept { std::abort(); }
  };
  const auto submit_probe = [&](std::atomic<bool> &completed) {
    const auto submitted = runtime.try_submit(
        {nodes, {}, leases, {}}, stages, {},
        {&completed,
         +[](void *context, sf::runtime_flow_result response) noexcept {
           check(response.nodes.size() == 1 &&
                 response.nodes[0].outcome == fl::outcome::success);
           static_cast<std::atomic<bool> *>(context)->store(true);
         }});
    check(submitted.has_value());
  };
  const auto retire_probe = [&](std::atomic<bool> const &completed) {
    wait_for(true, [&] {
      const auto metrics = runtime.metrics();
      return completed.load() && !metrics.managed_slot_occupied &&
             metrics.cpu && metrics.cpu->active_permits == 0 &&
             metrics.cpu->occupied_slots == 0 && metrics.cpu->delivering == 0;
    });
    for (std::size_t i = 0; i != 8; ++i)
      check(result[i] == (i + 2) % next.size());
    ++probes_delivered;
    ++deliveries;
    drain();
  };
  const auto run_job = [&](bool backlog, blocker *blocked) {
    std::atomic<bool> completed{};
    submit_probe(completed);
    if (backlog) {
      wait_for(false, [&] {
        const auto usage = runtime.metrics().cpu;
        return usage && usage->occupied_slots == 1 &&
               usage->delivering == (caller ? 0U : 1U) &&
               usage->active_permits == 0;
      });
      prefetch_clock_shift.fetch_add(std::chrono::nanoseconds{2ms}.count());
      if (blocked) {
        blocked->release.store(true);
        blocked->release.notify_one();
      }
    }
    retire_probe(completed);
    if (blocked)
      check(blocked->retired.load());
  };
  const auto run_probes = [&](bool backlog, bool slow) {
    inject_probe_service.store(slow);
    for (unsigned i = 0; i != 3; ++i) {
      if (!backlog || caller) {
        run_job(backlog, nullptr);
        continue;
      }
      const auto limit = actual_steady_now() + 2s;
      for (;;) {
        blocker blocked;
        auto hold_cpu = ex::connect(ex::schedule(runtime.task_scheduler()),
                                    blocker_receiver{&blocked});
        ex::start(hold_cpu);
        if (!blocked.busy) {
          wait_for(false, [&] { return blocked.entered.load(); });
          run_job(true, &blocked);
          break;
        }
        check(actual_steady_now() < limit);
        std::this_thread::yield();
      }
    }
  };
  const auto close_window = [&](reason decision, std::size_t samples = 3) {
    prefetch_clock_shift.fetch_add(
        std::chrono::nanoseconds{window_time}.count());
    ++windows;
    sf::runtime_prefetch_status sample;
    wait_for(false, [&] {
      const auto snapshot = runtime.metrics().prefetch;
      if (!snapshot || snapshot->windows != windows)
        return false;
      sample = *snapshot;
      check(sample.last_decision == decision && sample.samples == samples);
      return true;
    });
    drain();
    std::printf(
        "PREFETCH window=%llu decision=%u service=%lldns queue=%lldns "
        "samples=%zu misses=%llu eligible=%llu "
        "demand_only=%d trial=%d changes=%llu\n",
        static_cast<unsigned long long>(sample.windows),
        static_cast<unsigned>(sample.last_decision),
        static_cast<long long>(sample.service_median.value_or(0ns).count()),
        static_cast<long long>(sample.queue_median.value_or(0ns).count()),
        sample.samples, static_cast<unsigned long long>(sample.deadline_misses),
        static_cast<unsigned long long>(sample.deadline_eligible),
        static_cast<int>(sample.demand_only), static_cast<int>(sample.trial),
        static_cast<unsigned long long>(sample.changes));
    return sample;
  };
  const auto run_window = [&](bool backlog, bool slow, reason decision) {
    run_probes(backlog, slow);
    auto sample = close_window(decision);
    check(sample.deadline_misses == 0 && sample.deadline_eligible == 0);
    return sample;
  };
  run_window(false, false, reason::reference_recorded);
  if (scenario.starts_with("prefetch-stale-")) {
    run_window(false, true, reason::awaiting_confirmation);
    for (unsigned i = 0; i != 3; ++i)
      run_job(false, nullptr);
    prefetch_clock_shift.fetch_add(std::chrono::nanoseconds{3s}.count());
    static_cast<void>(runtime.drive(sf::runtime_lane::io, 1));
    const auto resumed = runtime.metrics().prefetch;
    if (!resumed)
      std::abort();
    check(resumed->samples == 0 && !resumed->demand_only &&
          resumed->last_decision == reason::insufficient_samples &&
          resumed->windows == windows + 3);
    windows = resumed->windows;

    // Complete a queued probe on the CPU lane; consume its completion only
    // after the associated control window has closed.
    std::atomic<bool> delayed{};
    submit_probe(delayed);
    wait_for(false, [&] {
      const auto usage = runtime.metrics().cpu;
      return usage && usage->occupied_slots == 1;
    });
    check(runtime.drive(sf::runtime_lane::cpu, 1) ==
          sf::runtime_progress::progress);
    check(!delayed.load() && runtime.metrics().offers.unfinished.has_value());
    close_window(reason::insufficient_samples, 0);
    retire_probe(delayed);
    close_window(reason::insufficient_samples, 0);
    run_window(false, true, reason::awaiting_confirmation);
    check(changes == 0 && demand_calls == 0);
  } else if (rates || handoff) {
    enum class file_case : std::uint8_t {
      timely,
      expired,
      undated,
      canceled,
      failed,
      paired
    };
    const auto run_file = [&](file_case test, bool cross_window = false) {
      const int fd = ::memfd_create("prefetch deadline fixture", MFD_CLOEXEC);
      check(fd >= 0);
      if (test != file_case::failed)
        check(::pwrite(fd, next.data(), sizeof(next), 0) == sizeof(next));
      const auto file = sf::runtime_file::inspect(fd);
      if (!file)
        std::abort();
      const std::array files{*file};
      const std::array ranges{fl::access{2, 0, 32, read_write}};
      const fl::node file_node{io_route, ranges};
      const std::array file_nodes{file_node, file_node};
      const std::array dependency{fl::edge{0, 1}};
      std::optional<std::chrono::steady_clock::time_point> deadline;
      if (test != file_case::undated)
        deadline = test == file_case::expired
                       ? std::chrono::steady_clock::time_point::min()
                       : std::chrono::steady_clock::now() + 500ms;
      const sf::runtime_file_stage file_stage{
          sf::runtime_file_action::read_exactly, 0, 0, 0, deadline};
      const std::array<sf::runtime_stage, 2> file_stages{file_stage,
                                                         file_stage};
      struct file_completion {
        std::atomic<bool> done{};
        file_case expected_case;
        sf::runtime &runtime;
        std::uint64_t next_delivery;
      } completed{.expected_case = test,
                  .runtime = runtime,
                  .next_delivery = std::uint64_t{deliveries} + 1};
      sf::inplace_stop_source stop;
      if (test == file_case::canceled)
        stop.request_stop();
      const std::size_t node_count = test == file_case::paired ? 2 : 1;
      check(runtime
                .try_submit(
                    {std::span{file_nodes}.first(node_count),
                     std::span{dependency}.first(node_count - 1),
                     leases,
                     {}},
                    std::span{file_stages}.first(node_count), files,
                    {&completed,
                     +[](void *context,
                         sf::runtime_flow_result response) noexcept {
                       auto &state = *static_cast<file_completion *>(context);
                       const auto metrics = state.runtime.metrics();
                       check(metrics.offers.unfinished &&
                             metrics.offers.delivered == state.next_delivery);
                       check(state.runtime.join() ==
                             sf::runtime_join::would_deadlock);
                       check(response.nodes.size() ==
                             (state.expected_case == file_case::paired ? 2U
                                                                       : 1U));
                       const auto &node = response.nodes[0];
                       switch (state.expected_case) {
                       case file_case::expired:
                       case file_case::failed: {
                         const auto *error =
                             std::get_if<sf::io::io_error>(&node.detail);
                         check(node.outcome == fl::outcome::failed && error &&
                               error->stop ==
                                   (state.expected_case == file_case::expired
                                        ? sf::io::stop_reason::deadline
                                        : sf::io::stop_reason::none));
                         break;
                       }
                       case file_case::canceled:
                         check(node.outcome == fl::outcome::stopped);
                         break;
                       case file_case::paired:
                         check(response.nodes.back().outcome ==
                               fl::outcome::success);
                         [[fallthrough]];
                       default:
                         check(node.outcome == fl::outcome::success);
                         break;
                       }
                       state.done.store(true);
                     }},
                    stop.get_token())
                .has_value());
      if (cross_window) {
        check(runtime.metrics().offers.unfinished.has_value());
        const auto open_offer = close_window(reason::insufficient_samples, 0);
        check(open_offer.deadline_misses == 0 &&
              open_offer.deadline_eligible == 0);
      }
      wait_for(false, [&] {
        return completed.done.load() &&
               !runtime.metrics().managed_slot_occupied;
      });
      ++deliveries;
      drain();
    };
    auto assert_rate = [&](reason decision, std::uint64_t missed,
                           std::uint64_t eligible) {
      const auto sample = close_window(decision);
      check(sample.deadline_misses == missed &&
            sample.deadline_eligible == eligible);
      return sample;
    };
    if (handoff) {
      if (lossy) {
        for (unsigned i = 0; i != 4; ++i)
          run_file(file_case::undated);
        check(runtime.metrics().trace_losses[1] > 0);
      }

      for (auto test :
           {file_case::timely, file_case::expired, file_case::failed}) {
        const auto lost_before = runtime.metrics().trace_losses[1];
        cross_handoff_boundary.store(true);
        run_file(test);
        check(!cross_handoff_boundary.load());
        if (lossy)
          check(runtime.metrics().trace_losses[1] > lost_before);
        else
          check(last_handoff - last_memory_release >= 1s &&
                last_handoff - last_memory_release < 2s);

        sf::runtime_prefetch_status previous;
        wait_for(false, [&] {
          const auto snapshot = runtime.metrics().prefetch;
          if (!snapshot || snapshot->windows != windows + 1)
            return false;
          previous = *snapshot;
          return true;
        });
        ++windows;
        const auto current = close_window(reason::insufficient_samples, 0);
        const unsigned expected_misses = test == file_case::expired ? 1 : 0;
        const unsigned expected_eligible = test == file_case::failed ? 0 : 1;
        std::printf("HANDOFF outcome=%u lossy=%d old=%llu/%llu new=%llu/%llu "
                    "expected=0/0 then %u/%u\n",
                    static_cast<unsigned>(test), static_cast<int>(lossy),
                    static_cast<unsigned long long>(previous.deadline_misses),
                    static_cast<unsigned long long>(previous.deadline_eligible),
                    static_cast<unsigned long long>(current.deadline_misses),
                    static_cast<unsigned long long>(current.deadline_eligible),
                    expected_misses, expected_eligible);
        attribution_correct &= previous.deadline_misses == 0 &&
                               previous.deadline_eligible == 0 &&
                               current.deadline_misses == expected_misses &&
                               current.deadline_eligible == expected_eligible;
      }
    } else {
      run_probes(false, true);
      run_file(file_case::paired);
      run_file(file_case::expired);
      run_file(file_case::undated);
      run_file(file_case::canceled);
      run_file(file_case::failed);
      check(!runtime.try_submit({nodes, {}, leases, {}}, {}, {}, {}));
      assert_rate(reason::awaiting_confirmation, 1, 2);

      run_probes(false, true);
      run_file(file_case::timely);
      check(assert_rate(reason::service_regressed, 0, 1).trial);
      run_probes(false, false);
      run_file(file_case::undated);
      check(assert_rate(reason::dwell, 0, 0).trial);
      run_probes(false, false);
      run_file(file_case::timely);
      check(assert_rate(reason::dwell, 0, 1).trial);
      run_probes(false, false);
      run_file(file_case::timely);
      run_file(file_case::timely);
      const auto retained_mode = assert_rate(reason::service_improved, 0, 2);
      check(retained_mode.demand_only && !retained_mode.trial);
      run_probes(false, false);
      run_file(file_case::expired);
      run_file(file_case::timely);
      check(!assert_rate(reason::deadline_rate_increased, 1, 2).demand_only);
      run_window(false, false, reason::service_stable);
      check(changes == 2 && rollback_changes == 1);
      if (caller) {
        run_file(file_case::expired, true);
        const auto finished = close_window(reason::insufficient_samples, 0);
        check(finished.deadline_misses == 1 && finished.deadline_eligible == 1);
      }
    }
  } else if (scenario.starts_with("prefetch-service-")) {
    const auto confirming =
        run_window(false, true, reason::awaiting_confirmation);
    check(confirming.service_median &&
          *confirming.service_median >= regression);
    const auto trial = run_window(false, true, reason::service_regressed);
    check(trial.demand_only && trial.trial && trial.changes == 1);
    run_window(false, true, reason::dwell);
    run_window(false, true, reason::dwell);
    const auto rolled_back =
        run_window(false, true, reason::insufficient_improvement);
    check(!rolled_back.demand_only && rolled_back.changes == 2);
    run_window(false, false, reason::service_stable);
    check(prefetch_calls == 12 && demand_calls == 9 && changes == 2 &&
          rollback_changes == 1);
  } else {
    for (int i = 0; i != 3; ++i) {
      const auto sample = run_window(true, false, reason::service_stable);
      check(sample.queue_median && sample.service_median &&
            *sample.queue_median >= 2ms &&
            *sample.service_median < regression && !sample.demand_only &&
            sample.changes == 0);
    }
    check(prefetch_calls == 12 && demand_calls == 0 && changes == 0);
  }
  const auto metrics = runtime.metrics();
  check(metrics.offers.offered == deliveries + (rates ? 1U : 0U) &&
        metrics.offers.delivered == deliveries && !metrics.offers.unfinished &&
        metrics.offers.rejected == (rates ? 1U : 0U) &&
        metrics.offers.expired ==
            (rates ? (caller ? 3U : 2U) : (handoff ? 1U : 0U)));
  check(metrics.cpu &&
        metrics.cpu->modeled_traffic.prefetch_requests ==
            std::uint64_t{prefetch_calls.load()} * 16 &&
        metrics.cpu->modeled_traffic.irregular_accesses ==
            std::uint64_t{probes_delivered} * 16);
  check(metrics.retention && metrics.retention->retained == 192 &&
        metrics.retention->reserved == 0);
  check(!metrics.hardware.memory_traffic && !metrics.hardware.reclaim_events &&
        (lossy || std::ranges::all_of(metrics.trace_losses,
                                      [](auto lost) { return lost == 0; })));

  runtime.request_shutdown(sf::shutdown_mode::drain);
  if (caller)
    drive_to_retirement(runtime);
  check(runtime.join() == sf::runtime_join::joined);
  check(starts.load() == joins.load() &&
        allocations.load() == heap_after_start);
  owner = std::unexpected(sf::initialization_error{});
  for (auto &lease : retained)
    lease.reset();
  check(root.try_usage()->retained == 0 && reclamation.finish().has_value());
  std::free(allocation);
  return attribution_correct ? 0 : 1;
}

int observation_flight(sf::runtime_agent_mode mode, int cpu) {
  const auto page = ::sysconf(_SC_PAGESIZE);
  check(page > 0);
  const auto extent = static_cast<std::size_t>(page);
  auto *mapping = ::mmap(nullptr, extent, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  check(mapping != MAP_FAILED);
  const bool cycles = perf_available(PERF_COUNT_HW_CPU_CYCLES);
  const bool cache = perf_available(PERF_COUNT_HW_CACHE_MISSES);
  unsigned char page_status{};
  sf::runtime_hardware_sampler hardware;
  check(!hardware.prepare(
      {.mapping = {static_cast<std::byte *>(mapping), extent}}));
  check(
      hardware.prepare({.mapping = {static_cast<std::byte *>(mapping), extent},
                        .residency_scratch = {&page_status, 1},
                        .sample_host_vmstat = true}));
  hardware.collect();
  const auto before_touch = hardware.latest();
  check(before_touch.page_faults && before_touch.mapped_bytes == extent &&
        before_touch.resident_bytes == 0);
  *static_cast<volatile char *>(mapping) = 'a';

  arenas memory;
  sf::runtime_control control;
  const bool caller = mode == sf::runtime_agent_mode::caller_driven;
  sf::runtime_config config{.agent_mode = mode,
                            .cpu = cpu,
                            .authorized_threads = caller ? 0U : 3U,
                            .development_probe = true,
                            .storage = memory.binding(),
                            .control = &control,
                            .hardware_sampler = &hardware};
  const auto layout = sf::runtime_requirements(config);
  check(layout.has_value());
  void *allocation{};
  check(::posix_memalign(&allocation, layout->alignment,
                         std::max(layout->bytes, layout->control_bytes) + 1) ==
        0);
  config.backing = {static_cast<std::byte *>(allocation), layout->bytes + 1};
  auto owner = verify_startup(config);
  if (!owner) {
    std::free(allocation);
    check(::munmap(mapping, extent) == 0);
    return 77;
  }
  auto &runtime = **owner;
  observation_pause pause;
  std::thread sampler([&] {
    pause_snapshot = &pause;
    static_cast<void>(runtime.metrics());
    pause_snapshot = nullptr;
  });
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (!pause.entered.load(std::memory_order_acquire)) {
    check(std::chrono::steady_clock::now() < deadline);
    std::this_thread::yield();
  }

  // Both resource owners must progress to completion while the observer is
  // suspended inside metrics(), including caller-driven lane progress.
  auto reservation = memory.read.try_reserve(memory.read_generation);
  check(reservation.has_value());
  auto lease = reservation->materialize();
  std::atomic<bool> ran{};
  const std::array nodes{fl::node{cpu_route, {}}};
  const std::array<sf::runtime_stage, 1> stages{sf::runtime_task_stage{
      &ran, +[](void *context, fl::node_id, fl::stage const &) noexcept {
        static_cast<std::atomic<bool> *>(context)->store(true);
        return fl::outcome::success;
      }}};
  std::atomic<bool> delivered{};
  check(runtime
            .try_submit(
                {nodes, {}, {}, {}}, stages, {},
                {&delivered,
                 +[](void *context, sf::runtime_flow_result result) noexcept {
                   check(result.nodes.size() == 1 &&
                         result.nodes.front().outcome == fl::outcome::success);
                   static_cast<std::atomic<bool> *>(context)->store(true);
                 }})
            .has_value());
  while (!delivered.load()) {
    if (caller) {
      static_cast<void>(runtime.drive(sf::runtime_lane::io, 1));
      static_cast<void>(runtime.drive(sf::runtime_lane::cpu, 1));
    }
    check(std::chrono::steady_clock::now() < deadline);
    std::this_thread::yield();
  }
  check(ran.load() && !pause.resume.load());
  lease.reset();
  pause.resume.store(true, std::memory_order_release);
  pause.resume.notify_one();
  sampler.join();
  check(pause.mutex_attempts == 0);

  exercise_submit_producers(runtime);
  hardware.collect();
  const auto sample = runtime.metrics().hardware;
  check(sample.page_faults > before_touch.page_faults &&
        sample.minor_page_faults > before_touch.minor_page_faults &&
        sample.major_page_faults && sample.resident_bytes == extent &&
        sample.mapped_bytes == extent);
  check(
      (!cycles || (sample.cpu_cycles.value_or(0) > 0 && sample.pmu_scaling &&
                   sample.pmu_scaling->scale(sample.cpu_cycles.value_or(0)))) &&
      (!cache || (sample.cache_events && sample.cache_misses)));
  if (sample.last_level_read_misses) {
    const auto scaled = sample.last_level_read_misses->timing.scale(
        sample.last_level_read_misses->raw);
    if (scaled && ::sysconf(_SC_LEVEL3_CACHE_LINESIZE) > 0)
      check(sample.memory_traffic.has_value());
  } else {
    check(!sample.memory_traffic);
  }
  check(!sf::runtime_pmu_scaling{}.scale(13));
  check((sf::runtime_pmu_scaling{20ns, 10ns}.scale(13) == 26));
  sf::runtime_hardware_sampler without_pmu;
  check(without_pmu.prepare({.sample_thread_pmu = false}));
  without_pmu.collect();
  const auto process_only = without_pmu.latest();
  check(process_only.page_faults && !process_only.pmu_scaling &&
        !process_only.cache_misses && !process_only.memory_traffic &&
        !process_only.resident_bytes && !process_only.mapped_bytes &&
        !process_only.reclaim_events && !process_only.compaction_events);
  std::printf(
      "OBS process faults %llu -> %llu, resident %zu -> %zu, "
      "host reclaim=%d compact=%d PMU cycles=%llu enabled=%lldns "
      "running=%lldns cache=%d traffic=%d\n",
      static_cast<unsigned long long>(before_touch.page_faults.value_or(0)),
      static_cast<unsigned long long>(sample.page_faults.value_or(0)),
      before_touch.resident_bytes.value_or(0),
      sample.resident_bytes.value_or(0),
      static_cast<int>(sample.reclaim_events.has_value()),
      static_cast<int>(sample.compaction_events.has_value()),
      static_cast<unsigned long long>(sample.cpu_cycles.value_or(0)),
      static_cast<long long>(
          sample.pmu_scaling.value_or(sf::runtime_pmu_scaling{})
              .time_enabled.count()),
      static_cast<long long>(
          sample.pmu_scaling.value_or(sf::runtime_pmu_scaling{})
              .time_running.count()),
      static_cast<int>(sample.cache_misses.has_value()),
      static_cast<int>(sample.memory_traffic.has_value()));

  runtime.request_shutdown(sf::shutdown_mode::drain);
  if (caller)
    drive_to_retirement(runtime);
  check(runtime.join() == sf::runtime_join::joined);
  owner = std::unexpected(sf::initialization_error{});
  std::free(allocation);
  check(::munmap(mapping, extent) == 0);
  return 0;
}
} // namespace

int main(int argc, char **argv) {
  check(argc == 2);
  const std::string_view scenario = argv[1];
  const bool owned = scenario == "owned" || scenario.ends_with("-owned");
  const int cpu = ::sched_getcpu();
  check(cpu >= 0);
  if (!owned) {
    cpu_set_t allowed{};
    CPU_SET(cpu, &allowed);
    check(::sched_setaffinity(0, sizeof(allowed), &allowed) == 0);
  }
  const auto mode = owned ? sf::runtime_agent_mode::runtime_owned
                          : sf::runtime_agent_mode::caller_driven;
  if (scenario.starts_with("parallel-"))
    return parallel_managed_flight(cpu, scenario);
  if (scenario == "lease-return-after-join")
    return lease_return_flight(cpu, true);
  if (scenario == "lease-return-during-detach")
    return lease_return_flight(cpu, false);
  if (scenario.starts_with("shutdown-deadline-"))
    return shutdown_deadline_flight(mode, cpu);
  if (scenario.starts_with("io-progress-"))
    return io_progress_flight(mode, cpu);
  if (scenario.starts_with("completion-"))
    return completion_flight(cpu, scenario);
  if (scenario == "scope-drain")
    return scope_drain_flight(cpu);
  if (scenario.starts_with("prefetch-"))
    return prefetch_flight(mode, cpu, scenario);
  if (scenario.starts_with("observation-"))
    return observation_flight(mode, cpu);
  // Run telemetry-denied only where perf_event_open is known to be denied,
  // e.g. with syscall fault injection scoped to the test process.
  if (scenario == "telemetry-none" || scenario == "telemetry-opt-out" ||
      scenario == "telemetry-denied")
    return telemetry_flight(cpu, scenario);
  if (scenario == "seal-after-task")
    return managed_flight(mode, cpu, false, false, node_boundary{4, 3});
  if (scenario == "seal-after-read")
    return managed_flight(mode, cpu, false, false, node_boundary{3, 2});
  if (scenario == "seal-after-vector")
    return managed_flight(mode, cpu, false, false, node_boundary{2, 0});
  if (scenario == "seal-after-write")
    return managed_flight(mode, cpu, false, false, node_boundary{0, 1});
  const bool expired = scenario.starts_with("expired-");
  if (scenario.starts_with("plan-") || scenario.starts_with("failure-") ||
      expired)
    return managed_flight(mode, cpu,
                          scenario.starts_with("failure-") || expired, expired);
  return flight(mode, cpu, scenario == "cancel");
}
