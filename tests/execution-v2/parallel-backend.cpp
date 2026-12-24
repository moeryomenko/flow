#include "../../src/cpu/workers/hosted-parallel.hpp"
#include "../../src/execution/parallel-pool.hpp"
#include "custom-stop.hpp"

#include <flow/execution.hpp>

#include <array>
#include <boost/ut.hpp>
#include <atomic>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <execution>
#include <iostream>
#include <latch>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <stop_token>
#include <semaphore>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace ex = flow::execution;
namespace th = flow::execution;
namespace repl = ex::parallel_scheduler_replacement;
using namespace std::chrono_literals;

namespace {

std::shared_ptr<ex::detail::parallel_pool> resource;
namespace native = flow::native_detail;
using publication = native::detail::pool_publication;

#if defined(TEST_PARALLEL_FAULTS)
std::atomic<int> reject_after{-1};
publication rejection = publication::busy;
thread_local bool fail_aligned_allocation = false;
thread_local std::size_t count_aligned_allocations = 0;
thread_local void *accepted_context = nullptr;
thread_local void (*on_accepted)(void *) noexcept = nullptr;
#endif

#if defined(TEST_PARALLEL_FAULTS)
struct assist_probe;
thread_local assist_probe *on_arm = nullptr;

struct assist_probe {
  std::counting_semaphore<2> armed{0};
  bool hold_before_driver_wait;
  unsigned arms_remaining;

  explicit assist_probe(bool hold, unsigned arms = 1) noexcept
      : hold_before_driver_wait(hold), arms_remaining(arms) {}

  void observe() noexcept { on_arm = this; }
  bool wait_for_arm() { return armed.try_acquire_for(3s); }
  bool observed() const noexcept { return on_arm != this; }
};
#else
struct assist_probe {
  explicit assist_probe(bool, unsigned = 1) noexcept {}

  void observe() noexcept {}
  bool wait_for_arm() const noexcept { return true; }
  bool observed() const noexcept { return true; }
};
#endif

static_assert(std::atomic<unsigned>::is_always_lock_free,
              "par_unseq instrumentation must use lock-free atomics");

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';

    std::abort();
  }
}

void shape_edges(const ex::parallel_scheduler &sch) {
  const auto source = ex::schedule(sch);
  auto check = [&]<class Shape>(Shape shape, unsigned expected) {
    std::atomic<unsigned> calls{0};
    auto visit = [&](Shape) noexcept { ++calls; };
    require(th::sync_wait(ex::bulk(source, std::execution::par, shape, visit))
                    .has_value() &&
                calls == expected,
            "indexed shape-edge coverage");
    calls = 0;
    require(th::sync_wait(
                ex::bulk_unchunked(source, std::execution::par, shape, visit))
                    .has_value() &&
                calls == expected,
            "unchunked shape-edge coverage");
  };
  check(false, 0);
  check(true, 1);
  check(std::int8_t{-7}, 0);
  check(std::int8_t{7}, 7);
  check(std::uint8_t{255}, 255);

  constexpr auto limit = std::numeric_limits<std::size_t>::max();
  constexpr auto fixed = ex::detail::plan_bulk(limit, 16, {});
  constexpr auto guided = ex::detail::plan_bulk(
      limit, 8, {1, 8, ex::detail::partition_kind::guided});

  static_assert(fixed.participants == 16 && fixed.end_from(limit - 2) == limit);

  static_assert(guided.end_from(limit - 1) == limit && guided.end_from(0) > 0);

  static_assert(ex::detail::plan_bulk(0, 8, {}).participants == 1);
}

template <class Policy>
void coverage(const ex::parallel_scheduler &sch, const Policy &policy) {
  constexpr std::array<std::size_t, 16> shapes{
      0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 63, 64, 65, 257, 1024, 100003};
  constexpr bool serial =
      std::same_as<Policy, std::execution::sequenced_policy> ||
      std::same_as<Policy, std::execution::unsequenced_policy>;
  for (auto n : shapes) {
    for (unsigned form = 0; form < 3; ++form) {
      std::vector<std::atomic<unsigned>> counts(n);

      for (auto &x : counts)
        x.store(0, std::memory_order_relaxed);

      std::atomic<unsigned> calls{0}, malformed{0};
      auto index = [&](std::size_t i) noexcept {
        if (i >= n) {
          malformed.fetch_add(1, std::memory_order_relaxed);
          return;
        }

        counts[i].fetch_add(1, std::memory_order_relaxed);
      };
      if (form == 0) {
        auto result = th::sync_wait(
            ex::schedule(sch) |
            ex::bulk_chunked(
                policy, n, [&](std::size_t b, std::size_t e) noexcept {
                  calls.fetch_add(1, std::memory_order_relaxed);
                  if (b >= e || e > n) {
                    malformed.fetch_add(1, std::memory_order_relaxed);
                    return;
                  }

                  for (auto i = b; i < e; ++i)
                    index(i);
                }));
        boost::ut::expect(result.has_value()) << "chunked success";
        auto c = calls.load(std::memory_order_relaxed);
        boost::ut::expect(n ? (serial ? c == 1 : c > 0 && c <= n) : c == 0)
            << "invalid chunk count";
      } else if (form == 1) {
        auto result = th::sync_wait(ex::schedule(sch) |
                                    ex::bulk_unchunked(policy, n, index));
        boost::ut::expect(result.has_value()) << "unchunked success";
      } else {
        auto result =
            th::sync_wait(ex::schedule(sch) | ex::bulk(policy, n, index));
        boost::ut::expect(result.has_value()) << "indexed success";
      }

      boost::ut::expect(malformed.load(std::memory_order_relaxed) == 0)
          << "invalid range or index";
      for (auto &x : counts) {
        boost::ut::expect(x.load(std::memory_order_relaxed) == 1)
            << "coverage not exactly once";
      }
    }
  }
}

void packet_visibility(const ex::parallel_scheduler &sch) {
  // Distinct non-atomic elements witness the join's happens-before edge.
  constexpr std::size_t n = 257;

  std::atomic<const void *> address{nullptr};

  std::atomic<bool> different{false};
  auto answer = th::sync_wait(
      ex::schedule(sch) |
      ex::then([]() noexcept { return std::array<unsigned, n>{}; }) |
      ex::bulk_chunked(
          std::execution::par, n,
          [&](std::size_t b, std::size_t e, auto &packet) noexcept {
            const void *p = &packet;
            const void *empty = nullptr;
            if (!address.compare_exchange_strong(empty, p,
                                                 std::memory_order_relaxed) &&
                empty != p) {
              different.store(true, std::memory_order_relaxed);
            }

            for (auto i = b; i < e; ++i)
              packet[i] = static_cast<unsigned>(i + 1);
          }));
  require(answer.has_value(), "owned value packet absent");

  require(!different.load(std::memory_order_relaxed),
          "packet copied per worker");

  for (std::size_t i = 0; i < n; ++i)
    require(std::get<0>(*answer)[i] == i + 1, "write not visible to terminal");

  auto owned = std::make_unique<std::array<unsigned, n>>();
  auto *original = owned.get();
  auto move_only = th::sync_wait(
      ex::schedule(sch) | ex::then([owned = std::move(owned)]() mutable {
        return std::move(owned);
      }) |
      ex::bulk(std::execution::par, n,
               [original](std::size_t index, auto &packet) {
                 require(packet.get() == original,
                         "move-only packet identity changed");
                 (*packet)[index] = static_cast<unsigned>(index + 1);
               }));
  require(move_only && std::get<0>(*move_only).get() == original &&
              std::get<0>(*move_only)->back() == n,
          "move-only packet was not forwarded");
}

void errors(const ex::parallel_scheduler &sch) {
  struct test_error {
    int code;
  };

  std::atomic<unsigned> started{0}, returned{0};

  bool correct = false;

  try {
    static_cast<void>(th::sync_wait(
        ex::schedule(sch) |
        ex::bulk_unchunked(std::execution::par, 257, [&](int index) {
          started.fetch_add(1, std::memory_order_relaxed);

          struct on_exit {
            std::atomic<unsigned> &count;
            ~on_exit() { count.fetch_add(1, std::memory_order_relaxed); }
          } retire{returned};

          if (index % 16 == 3)
            throw test_error{index};
        })));
  } catch (const test_error &e) {
    correct = e.code >= 0 && e.code < 257 && e.code % 16 == 3;
  }

  require(correct, "lost original callable error");

  require(started.load(std::memory_order_relaxed) ==
              returned.load(std::memory_order_relaxed),
          "terminal before a callable returned");
}

struct copy_failure {};

struct throwing_copy {
  throwing_copy() = default;
  throwing_copy(const throwing_copy &) { throw copy_failure{}; }
  throwing_copy(throwing_copy &&) noexcept = default;

  void operator()(std::size_t) const noexcept {
    require(false, "invoked a callable whose copy threw");
  }
};

struct nonconst_copy {
  explicit nonconst_copy(std::atomic<unsigned> &checks) noexcept
      : checks(&checks) {}
  template <std::same_as<nonconst_copy> T>
  nonconst_copy(T &other) noexcept
      : checks(other.checks), generation(++other.generation) {}
  nonconst_copy(const nonconst_copy &) = default;
  nonconst_copy(nonconst_copy &&) noexcept = default;

  void operator()(std::size_t) const noexcept {
    require(generation != 0, "callable lost the nonconst copy constructor");
    ++*checks;
  }

  std::atomic<unsigned> *checks;
  unsigned generation = 0;
};

static_assert(std::is_trivially_copy_constructible_v<nonconst_copy>);
static_assert(
    !std::is_trivially_constructible_v<nonconst_copy, nonconst_copy &>);

void copies(const ex::parallel_scheduler &sch) {
  auto source = ex::schedule(sch);
  auto work =
      source | ex::bulk_unchunked(std::execution::par, 257, throwing_copy{});
  try {
    static_cast<void>(th::sync_wait(std::move(work)));

    require(false, "missing callable copy error");
  } catch (const copy_failure &) {
  }

  auto packet = source | ex::then([]() -> const throwing_copy { return {}; }) |
                ex::bulk_unchunked(std::execution::par, 17,
                                   [](int, throwing_copy &) noexcept {
                                     require(false, "argument copy failed");
                                   });
  try {
    static_cast<void>(th::sync_wait(std::move(packet)));

    require(false, "missing argument copy error");
  } catch (const copy_failure &) {
  }

  std::atomic<unsigned> checks{0};
  require(th::sync_wait(source | ex::bulk_unchunked(std::execution::par, 257,
                                                    nonconst_copy{checks}))
                  .has_value() &&
              checks == 257,
          "nontrivial copy coverage");
}

struct completion_receipt {
  std::binary_semaphore done{0};
  std::binary_semaphore deleted{0};
  std::atomic<unsigned> count{0};
  unsigned channel{};
  void *owner{};
  void (*retire)(void *) noexcept {};
};

template <class Token> struct deleting_receiver {
  using receiver_concept = ex::receiver_tag;
  std::shared_ptr<completion_receipt> receipt;
  Token token;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
  void set_value() && noexcept { finish(1); }
  void set_error(std::exception_ptr) && noexcept { finish(2); }
  void set_stopped() && noexcept { finish(3); }
  void finish(unsigned channel) noexcept {
    auto keep = receipt; // independent of operation being deleted
    keep->channel = channel;
    keep->count.fetch_add(1, std::memory_order_relaxed);
    keep->retire(keep->owner);
    keep->deleted.release();
    keep->done.release();
  }
};

template <class Sender, class Trigger, class Token = std::stop_token>
void retirement(Sender &&sender, Token token, unsigned expected,
                Trigger trigger, bool stop_publisher = false) {
  auto receipt = std::make_shared<completion_receipt>();

  using Receiver = deleting_receiver<Token>;

  using Operation = ex::connect_result_t<Sender, Receiver>;

  auto operation =
      std::make_unique<Operation>(ex::detail::emplace_operation{[&] {
        return ex::connect(std::forward<Sender>(sender),
                           Receiver{receipt, token});
      }});
  receipt->owner = &operation;
  receipt->retire = [](void *p) noexcept {
    static_cast<std::unique_ptr<Operation> *>(p)->reset();
  };
  require(!receipt->done.try_acquire(), "operation completed before start");
#if defined(TEST_PARALLEL_FAULTS)
  if (stop_publisher) {
    accepted_context = receipt.get();
    on_accepted = [](void *context) noexcept {
      auto &local = *static_cast<completion_receipt *>(context);

      require(local.deleted.try_acquire_for(3s),
              "publisher beat operation deletion");
    };
  }
#else
  static_cast<void>(stop_publisher);
#endif
  ex::start(*operation);
#if defined(TEST_PARALLEL_FAULTS)
  on_accepted = nullptr;
  accepted_context = nullptr;
#endif
  // Never inspect the owner until callback synchronization.
  trigger();
  require(receipt->done.try_acquire_for(3s), "terminal timeout");
  require(!operation && receipt->channel == expected &&
              receipt->count.load(std::memory_order_relaxed) == 1,
          "operation did not retire exactly once");
}

void deleting_receiver_cases(const ex::parallel_scheduler &sch) {
  retirement(ex::schedule(sch), {}, 1, [] {}, true);

#if defined(TEST_PARALLEL_FAULTS)
  rejection = publication::full;

  reject_after.store(0, std::memory_order_release);

  retirement(ex::schedule(sch), {}, 2, [] {});
#endif

  std::stop_source pre_stop;
  pre_stop.request_stop();
  retirement(ex::schedule(sch), pre_stop.get_token(), 3, [] {});

  ex::inplace_stop_source direct_stop;
  direct_stop.request_stop();
  retirement(ex::schedule(sch), direct_stop.get_token(), 3, [] {});

  execution_test::stop_observation observation;
  retirement(
      ex::schedule(sch),
      execution_test::custom_stop_token{pre_stop.get_token(), &observation}, 3,
      [] {});

  require(observation.registrations == 1 && observation.retirements == 1,
          "foreign stop binding did not retire exactly once");

  retirement(
      ex::schedule(sch) |
          ex::bulk_chunked(std::execution::par, 257, [](int, int) noexcept {}),
      {}, 1, [] {}, true);
  retirement(ex::schedule(sch) |
                 ex::bulk_unchunked(std::execution::par, 257,
                                    [](int i) {
                                      if (i == 3)
                                        throw std::runtime_error("test error");
                                    }),
             {}, 2, [] {});

  std::stop_source mid_stop;

  std::binary_semaphore entered{0}, resume{0};

  std::atomic<unsigned> active{0};

  std::array<std::atomic<unsigned>, 257> visits{};
  retirement(
      ex::schedule(sch) |
          ex::bulk_unchunked(std::execution::par, 257,
                             [&](int i) {
                               require(visits[i].fetch_add(
                                           1, std::memory_order_relaxed) == 0,
                                       "canceled bulk repeated an index");
                               active.fetch_add(1, std::memory_order_relaxed);

                               if (i == 0) {
                                 entered.release();

                                 require(resume.try_acquire_for(3s),
                                         "stop fixture did not resume");
                               }

                               active.fetch_sub(1, std::memory_order_relaxed);
                             }),
      mid_stop.get_token(), 3, [&] {
        require(entered.try_acquire_for(3s), "stop fixture did not enter");

        mid_stop.request_stop();

        resume.release();
      });
  require(active.load(std::memory_order_relaxed) == 0,
          "stopped while execute still active");

  std::stop_source racing_stop;
  retirement(ex::schedule(sch) |
                 ex::bulk_unchunked(std::execution::par, 257,
                                    [&](int i) {
                                      if (i == 0) {
                                        racing_stop.request_stop();
                                        throw copy_failure{};
                                      }
                                    }),
             racing_stop.get_token(), 2, [] {});
}

void nested(const ex::parallel_scheduler &sch) {
  // The CTest watchdog detects a W=1 bounded-pool deadlock.
  auto answer = th::sync_wait(
      ex::schedule(sch) | ex::then([&] {
        auto inner =
            th::sync_wait(ex::schedule(sch) | ex::then([] { return 73; }));
        require(inner && std::get<0>(*inner) == 73, "nested schedule failed");

        auto bulk = th::sync_wait(
            ex::schedule(sch) | ex::then([] { return std::array<int, 32>{}; }) |
            ex::bulk(std::execution::par, 32,
                     [](int i, auto &out) { out[i] = 2 * i; }));
        require(bulk && std::get<0>(*bulk)[31] == 62, "nested bulk failed");

        auto delegated =
            th::sync_wait(ex::schedule(sch) | ex::let_value([] {
                            return ex::read_env(ex::get_delegation_scheduler) |
                                   ex::let_value([](auto &scheduler) {
                                     return ex::schedule(scheduler) |
                                            ex::then([] { return 53; });
                                   });
                          }));
        require(delegated && std::get<0>(*delegated) == 53,
                "nested delegation");

        ex::inplace_stop_source stop;
        stop.request_stop();
        require(!th::sync_wait(ex::schedule(sch) | ex::then([] { return 1; }) |
                               ex::write_env(ex::prop{ex::get_stop_token,
                                                      stop.get_token()})),
                "nested stop was lost");
        try {
          static_cast<void>(th::sync_wait(
              ex::schedule(sch) | ex::bulk(std::execution::par, 32,
                                           [](int) { throw copy_failure{}; })));

          require(false, "nested bulk error was lost");
        } catch (const copy_failure &) {
        }

        ex::run_loop other;
        std::jthread driver([&] { other.run(); });
        auto external =
            th::sync_wait(ex::schedule(other.get_scheduler()) | ex::then([&] {
                            other.finish();

                            return 17;
                          }));
        require(external && std::get<0>(*external) == 17,
                "different-resource wait");

        return 17;
      }));
  require(answer && std::get<0>(*answer) == 17, "nested outer failed");
}

// Width one: the only pool worker must help work published by another
// resource *after* nested sync_wait has started. On GNU linkers force the
// publication/completion into the failed-select/driver-wait window.
void nested_events(const ex::parallel_scheduler &sch) {
  enum class event_case { publish, delayed, local_post, stopped, error, close };

  for (auto mode :
       {event_case::publish, event_case::delayed, event_case::local_post,
        event_case::stopped, event_case::error, event_case::close}) {
    ex::run_loop other;
    std::jthread driver([&] { other.run(); });

    ex::inplace_stop_source stop;

    assist_probe probe(mode == event_case::publish ||
                           mode == event_case::local_post ||
                           mode == event_case::error,
                       mode == event_case::close ? 2 : 1);
    auto external = [&] {
      require(probe.wait_for_arm(), "assist never armed");
      // Exercise an already-parked driver too; timing is not an assertion.
      if (mode == event_case::delayed || mode == event_case::stopped ||
          mode == event_case::close)
        std::this_thread::sleep_for(2ms);
    };
    auto answer = th::sync_wait(
        ex::schedule(sch) | ex::then([&] {
          probe.observe();

          if (mode == event_case::publish || mode == event_case::delayed) {
            auto inner = th::sync_wait(
                ex::schedule(other.get_scheduler()) | ex::let_value([&] {
                  external();

                  return ex::schedule(sch) | ex::then([] { return 73; });
                }));
            require(inner && std::get<0>(*inner) == 73,
                    "publication after unsuccessful help");
          } else if (mode == event_case::local_post) {
            auto inner =
                th::sync_wait(ex::read_env(ex::get_delegation_scheduler) |
                              ex::let_value([&](auto &local) {
                                return ex::schedule(other.get_scheduler()) |
                                       ex::let_value([&, local] {
                                         external();

                                         return ex::schedule(local) |
                                                ex::then([] { return 53; });
                                       });
                              }));
            require(inner && std::get<0>(*inner) == 53,
                    "local post after unsuccessful help");
          } else if (mode == event_case::error) {
            try {
              static_cast<void>(th::sync_wait(
                  ex::schedule(other.get_scheduler()) | ex::then([&] {
                    external();
                    throw copy_failure{};
                  })));

              require(false, "external error did not propagate");
            } catch (const copy_failure &) {
            }
          } else {
            auto inner = th::sync_wait(
                ex::schedule(other.get_scheduler()) | ex::let_value([&] {
                  external();

                  if (mode == event_case::stopped) {
                    stop.request_stop();
                  } else {
                    resource->finish();
                    // Close must wake the driver and let it rearm while the
                    // external sender still owns terminal completion.
                    require(probe.wait_for_arm(),
                            "assist did not rearm after close");
                  }

                  return ex::schedule(sch) |
                         ex::write_env(
                             ex::prop{ex::get_stop_token, stop.get_token()});
                }));
            require(!inner, "stop/closed publication did not complete");
          }

          require(probe.observed(), "arm hook not reached");

          return 17;
        }));
    require(answer && std::get<0>(*answer) == 17, "nested event outer failed");

    other.finish();
  }
}

bool independent_agents(const ex::parallel_scheduler &scheduler) {
  std::binary_semaphore first_on_agent(0);

  std::binary_semaphore release_first(0);
  auto first = ex::schedule(scheduler) | ex::then([&]() noexcept {
                 first_on_agent.release();

                 return release_first.try_acquire_for(3s)
                            ? std::this_thread::get_id()
                            : std::thread::id{};
               });
  auto second = ex::schedule(scheduler) | ex::then([&]() noexcept {
                  const bool ready = first_on_agent.try_acquire_for(3s);

                  release_first.release();

                  return ready ? std::this_thread::get_id() : std::thread::id{};
                });

  const auto origin = std::this_thread::get_id();

  const auto result =
      th::sync_wait(ex::when_all(std::move(first), std::move(second)));

  return result && std::get<0>(*result) != std::thread::id{} &&
         std::get<1>(*result) != std::thread::id{} &&
         std::get<0>(*result) != origin && std::get<1>(*result) != origin &&
         std::get<0>(*result) != std::get<1>(*result);
}

void overlap(const ex::parallel_scheduler &sch) {
  // Implementation qualification, NOT a normative minimum concurrency claim.
  // Run only with controlled >=2 worker lanes and a parallel-sized shape.
  std::binary_semaphore second_entered{0};

  std::atomic<unsigned> entrants{0};

  std::atomic<bool> overlapped{false};

  std::array<std::thread::id, 2> agents;
  auto result =
      th::sync_wait(ex::schedule(sch) |
                    ex::bulk_chunked(std::execution::par, 4096, [&](int, int) {
                      auto ticket =
                          entrants.fetch_add(1, std::memory_order_relaxed);
                      if (ticket == 0) {
                        agents[0] = std::this_thread::get_id();

                        overlapped.store(second_entered.try_acquire_for(3s),
                                         std::memory_order_relaxed);
                      } else if (ticket == 1) {
                        agents[1] = std::this_thread::get_id();

                        second_entered.release();
                      }
                    }));
  require(result.has_value(), "overlap bulk failed");

  require(overlapped.load(std::memory_order_relaxed),
          "no actual concurrent chunks");

  require(agents[0] != agents[1] && agents[0] != std::this_thread::get_id() &&
              agents[1] != std::this_thread::get_id(),
          "bulk did not use two resource agents");
}

void nested_two(const ex::parallel_scheduler &sch) {
  // Run only with width=2 and sufficient capacity; both workers block in a
  // *finite* sync_wait dependency after they independently start.
  std::binary_semaphore first_ready{0}, second_ready{0};
  auto first =
      ex::schedule(sch) | ex::then([&] {
        first_ready.release();

        require(second_ready.try_acquire_for(3s), "peer not started");

        auto r = th::sync_wait(ex::schedule(sch) | ex::then([] { return 1; }));
        require(r && std::get<0>(*r) == 1, "nested first failed");

        return 11;
      });
  auto second =
      ex::schedule(sch) | ex::then([&] {
        second_ready.release();

        require(first_ready.try_acquire_for(3s), "peer not started");

        auto r = th::sync_wait(ex::schedule(sch) | ex::then([] { return 2; }));
        require(r && std::get<0>(*r) == 2, "nested second failed");

        return 22;
      });
  auto answer =
      th::sync_wait(ex::when_all(std::move(first), std::move(second)));
  require(answer && std::get<0>(*answer) == 11 && std::get<1>(*answer) == 22,
          "two nested waits failed");
}

template <std::size_t... I>
void nested_workers(const ex::parallel_scheduler &sch,
                    std::index_sequence<I...>) {
  std::latch entered(sizeof...(I));
  auto body = [&](std::size_t index) {
    return ex::schedule(sch) | ex::then([&, index] {
             entered.arrive_and_wait();

             nested(sch);

             return index;
           });
  };
  auto answer = th::sync_wait(ex::when_all(body(I)...));
  require(answer && *answer == std::tuple{I...}, "all-lane nested wait failed");
}

template <std::size_t... I>
void nested_delayed_workers(const ex::parallel_scheduler &sch,
                            std::index_sequence<I...>) {
  std::latch entered(sizeof...(I));
  std::latch publish_together(sizeof...(I));
  auto body = [&](std::size_t index) {
    return ex::schedule(sch) | ex::then([&, index] {
             entered.arrive_and_wait();

             ex::run_loop other;
             std::jthread driver([&] { other.run(); });
             assist_probe probe(false);
             probe.observe();
             auto result = th::sync_wait(
                 ex::schedule(other.get_scheduler()) | ex::let_value([&] {
                   require(probe.wait_for_arm(), "peer never armed");

                   publish_together.arrive_and_wait();

                   return ex::schedule(sch) |
                          ex::then([index] { return index; });
                 }));
             require(probe.observed(), "peer arm hook not reached");
             require(result && std::get<0>(*result) == index,
                     "concurrent delayed publication lost");
             other.finish();

             return index;
           });
  };
  auto answer = th::sync_wait(ex::when_all(body(I)...));
  require(answer && *answer == std::tuple{I...},
          "all-lane delayed nested wait failed");
}

struct direct_proxy : repl::bulk_item_receiver_proxy {
  std::mutex mutex;
  std::condition_variable changed;
  unsigned channel = 0;
  std::exception_ptr error;
  std::thread::id agent;
  std::span<std::atomic<unsigned>> counts;
  bool singleton = false;
  bool acknowledge = false;
  ex::inplace_stop_source source;
  std::binary_semaphore *entered = nullptr;
  std::binary_semaphore *resume = nullptr;

  auto query_stop_token() const noexcept
      -> std::optional<ex::inplace_stop_token> override {
    return source.get_token();
  }

  void set_value() noexcept override { complete(1); }
  void set_error(std::exception_ptr failure) noexcept override {
    error = std::move(failure);

    complete(2);
  }
  void set_stopped() noexcept override { complete(3); }

  void execute(std::size_t begin, std::size_t end) noexcept override {
    require(begin < end && end <= counts.size() &&
                (!singleton || end - begin == 1),
            "backend delivered a malformed execute range");
    for (auto i = begin; i != end; ++i)
      require(counts[i].fetch_add(1, std::memory_order_relaxed) == 0,
              "backend delivered a duplicate index");
  }

  void complete(unsigned event) noexcept {
    if (entered) {
      entered->release();
      require(resume->try_acquire_for(3s),
              "blocked pool worker was not released");
    }

    const std::lock_guard lock(mutex);
    require(channel == 0, "duplicate terminal completion");

    agent = std::this_thread::get_id();
    channel = event;
    acknowledge = true;

    changed.notify_one();
  }

  unsigned wait() noexcept {
    std::unique_lock lock(mutex);
    require(changed.wait_for(lock, 3s, [&] { return acknowledge; }),
            "direct backend completion timeout");

    return channel;
  }
};

void saturation() {
  ex::detail::parallel_pool pool(1, 1);

  std::binary_semaphore entered{0}, resume{0};

  direct_proxy blocker, accepted, full, closed;

  blocker.entered = &entered;
  blocker.resume = &resume;

  std::array<std::byte, 128> first{}, second{}, third{}, fourth{};
  pool.schedule(blocker, first);

  require(entered.try_acquire_for(3s), "blocking worker never started");

  pool.schedule(accepted, second);
  pool.schedule(full, third);
  require(full.wait() == 2 && full.agent == std::this_thread::get_id(),
          "queue full did not deliver inline error");

  pool.finish();
  pool.schedule(closed, fourth);
  require(closed.wait() == 3 && closed.agent == std::this_thread::get_id(),
          "closed pool did not deliver inline stopped");

  resume.release();

  pool.join();

  require(blocker.wait() == 1 && accepted.wait() == 1,
          "accepted work did not drain before join");
}

void scratch_and_faults() {
  ex::detail::parallel_pool pool(4, 64);

  std::array<std::byte, 513> scratch{};

  direct_proxy small, normal;

  const auto tiny = std::span(scratch).subspan(1, 1);
  const auto aligned = std::span(scratch).subspan(1);
#if defined(TEST_PARALLEL_FAULTS)
  count_aligned_allocations = 0;
#endif
  pool.schedule(small, tiny);
  require(small.wait() == 1 && scratch[1] == std::byte{} &&
              small.agent != std::this_thread::get_id(),
          "undersized scratch fallback");

  pool.schedule(normal, aligned);
  require(normal.wait() == 1 && normal.agent != std::this_thread::get_id(),
          "ordinary scratch placement");
#if defined(TEST_PARALLEL_FAULTS)
  require(count_aligned_allocations == 1, "schedule fallback allocation count");

  direct_proxy allocation_failure, bulk_allocation_failure;

  fail_aligned_allocation = true;

  pool.schedule(allocation_failure, {});
  pool.schedule_bulk_chunked(257, bulk_allocation_failure, {});

  fail_aligned_allocation = false;

  require(allocation_failure.wait() == 2 &&
              allocation_failure.agent == std::this_thread::get_id(),
          "failed scratch allocation placement");

  require(bulk_allocation_failure.wait() == 2 &&
              bulk_allocation_failure.agent == std::this_thread::get_id(),
          "failed bulk scratch allocation placement");
  try {
    std::rethrow_exception(allocation_failure.error);

    require(false, "scratch allocation did not report bad_alloc");
  } catch (const std::bad_alloc &) {
  }

  for (auto result :
       {publication::busy, publication::full, publication::closed}) {
    direct_proxy rejected;

    rejection = result;

    reject_after.store(0, std::memory_order_release);

    pool.schedule_bulk_chunked(257, rejected, aligned);
    require(rejected.wait() == (result == publication::closed ? 3U : 2U) &&
                rejected.agent == std::this_thread::get_id(),
            "coordinator rejection did not complete inline");

    reject_after.store(-1, std::memory_order_relaxed);
  }
#endif

  direct_proxy pre_stopped;

  pre_stopped.source.request_stop();

  pool.schedule_bulk_unchunked(257, pre_stopped, {});
  require(pre_stopped.wait() == 3 &&
              pre_stopped.agent == std::this_thread::get_id(),
          "bulk pre-stop should not publish or execute");

  direct_proxy unchunked;

  std::array<std::atomic<unsigned>, 257> counts{};
  unchunked.counts = counts;
  unchunked.singleton = true;
#if defined(TEST_PARALLEL_FAULTS)
  rejection = publication::full;

  reject_after.store(2, std::memory_order_release);

  accepted_context = &unchunked;
  on_accepted = [](void *context) noexcept {
    require(static_cast<direct_proxy *>(context)->wait() == 1,
            "bulk did not finish while its publisher remained active");
  };
#endif
  pool.schedule_bulk_unchunked(counts.size(), unchunked, tiny);
#if defined(TEST_PARALLEL_FAULTS)
  on_accepted = nullptr;
  accepted_context = nullptr;

  require(reject_after.exchange(-1, std::memory_order_relaxed) == -1,
          "helper publication fault did not fire");
#endif
  require(unchunked.wait() == 1, "partial fan-out rejected the bulk");

  for (const auto &count : counts)
    require(count == 1, "partial fan-out lost work");

  pool.finish();
  pool.join();
}

void stress(const ex::parallel_scheduler &sch) {
  std::array<std::thread::id, 2> agents{};

  for (unsigned i = 0; i != 10'000; ++i) {
    auto answer = th::sync_wait(ex::schedule(sch) | ex::then([] {
                                  return std::this_thread::get_id();
                                }));
    require(answer.has_value(), "stress schedule rejected");

    const auto id = std::get<0>(*answer);

    require(id != std::this_thread::get_id(), "successful caller-runs");
    if (agents[0] == std::thread::id{})
      agents[0] = id;
    if (agents[0] != id && agents[1] == std::thread::id{})
      agents[1] = id;

    require(agents[0] == id || agents[1] == id, "worker population grew");
  }

  for (unsigned i = 0; i != 100; ++i) {
    ex::detail::parallel_pool pool(2, 2);

    std::latch ready(3);

    direct_proxy first, second;
    std::jthread a([&] {
      std::array<std::byte, 64> scratch;

      ready.arrive_and_wait();

      pool.schedule(first, scratch);
      require(first.wait() != 2, "scoped publication unexpectedly failed");
    });
    std::jthread b([&] {
      std::array<std::byte, 64> scratch;

      ready.arrive_and_wait();

      pool.schedule(second, scratch);
      require(second.wait() != 2, "scoped publication unexpectedly failed");
    });
    ready.arrive_and_wait();

    pool.finish();
    pool.join();
  }
}

struct allocator_receipt {
  std::size_t allocations = 0;
  std::size_t frees = 0;
  std::size_t bytes = 0;
  std::size_t alignment = 0;
  bool reject = false;
};

template <class T> struct test_allocator {
  using value_type = T;
  allocator_receipt *receipt;

  explicit test_allocator(allocator_receipt &receipt) noexcept
      : receipt(&receipt) {}
  template <class U>
  test_allocator(const test_allocator<U> &other) noexcept
      : receipt(other.receipt) {}

  T *allocate(std::size_t count) {
    if (receipt->reject)
      throw std::bad_alloc{};

    ++receipt->allocations;
    receipt->bytes = count * sizeof(T);
    receipt->alignment = alignof(T);

    return std::allocator<T>{}.allocate(count);
  }
  void deallocate(T *p, std::size_t count) noexcept {
    ++receipt->frees;
    std::allocator<T>{}.deallocate(p, count);
  }
  bool operator==(const test_allocator &) const noexcept = default;
};

struct oversized_scheduler : ex::inline_scheduler {
  struct sender {
    using sender_concept = ex::sender_tag;

    template <class Self, class... E>
    static consteval auto get_completion_signatures() {
      return ex::completion_signatures<ex::set_value_t()>{};
    }

    template <class R> struct alignas(128) operation {
      using operation_state_concept = ex::operation_state_tag;

      R receiver;
      std::array<std::byte, 512> storage{};

      void start() & noexcept { ex::set_value(std::move(receiver)); }
    };

    template <class R> auto connect(R receiver) const {
      return operation<R>{std::move(receiver)};
    }
  };

  sender schedule() const noexcept { return {}; }
};

void erased_scheduler() {
  static_assert(
      !std::constructible_from<ex::task_scheduler, ex::parallel_scheduler>);

  allocator_receipt counts;
  {
    const ex::task_scheduler erased(ex::inline_scheduler{},
                                    test_allocator<std::byte>{counts});

    require(counts.allocations == 1, "missing erased scheduler allocation");

    retirement(ex::schedule(erased), ex::never_stop_token{}, 1, [] {});

    require(counts.allocations == 2 && counts.frees == 1,
            "typed operation does not use the supplied allocator");

    counts.reject = true;

    try {
      auto disconnected = ex::connect(
          ex::schedule(erased), deleting_receiver<ex::never_stop_token>{});
      static_cast<void>(disconnected);

      require(false, "erased connect allocation should throw");
    } catch (const std::bad_alloc &) {
    }

    counts.reject = false;

    auto work =
        ex::schedule(erased) | ex::then([&] { counts.reject = true; }) |
        ex::bulk_unchunked(std::execution::par, 1, [](int) {
          require(false, "erased bulk allocation should fail before execute");
        });
    try {
      static_cast<void>(th::sync_wait(std::move(work)));

      require(false, "missing erased bulk allocation error");
    } catch (const std::bad_alloc &) {
      require(counts.reject, "erased bulk failed before predecessor value");
    }
  }

  require(counts.allocations == counts.frees,
          "typed erased allocations leaked");

  allocator_receipt oversized;
  {
    const ex::task_scheduler erased(oversized_scheduler{},
                                    test_allocator<std::byte>{oversized});
    retirement(ex::schedule(erased), ex::never_stop_token{}, 1, [] {});

    require(oversized.allocations == 2 && oversized.bytes >= 512 &&
                oversized.alignment >= 128,
            "typed operation ignored oversized or over-aligned allocation");
  }

  require(oversized.frees == oversized.allocations,
          "over-aligned typed operation leaked");

  ex::run_loop loop;
  const ex::task_scheduler asynchronous(loop.get_scheduler());
  std::jthread driver([&] { loop.run(); });

  retirement(ex::schedule(asynchronous), ex::never_stop_token{}, 1, [] {});

  loop.finish();
}
} // namespace

#if defined(TEST_PARALLEL_FAULTS)
#define HOSTED_PUBLISH_SYMBOL                                                  \
  "_ZN4flow13native_detail22hosted_parallel_access7publishERNS0_17fixed_"      \
  "thread_poolERNS0_20hosted_parallel_workE"
extern "C" auto real_publish(native::fixed_thread_pool &,
                             native::hosted_parallel_work &) noexcept
    -> publication asm("__real_" HOSTED_PUBLISH_SYMBOL);
extern "C" auto wrap_publish(native::fixed_thread_pool &,
                             native::hosted_parallel_work &) noexcept
    -> publication asm("__wrap_" HOSTED_PUBLISH_SYMBOL);

auto wrap_publish(native::fixed_thread_pool &pool,
                  native::hosted_parallel_work &work) noexcept -> publication {
  if (reject_after.load(std::memory_order_acquire) >= 0 &&
      reject_after.fetch_sub(1, std::memory_order_acq_rel) == 0)
    return rejection;

  const auto result = real_publish(pool, work);

  if (result == publication::accepted && on_accepted)
    on_accepted(accepted_context);

  return result;
}

extern "C" bool real_arm(void *, std::atomic<unsigned> &) noexcept
    asm("__real_" HOSTED_ARM_SYMBOL);
extern "C" bool wrap_arm(void *, std::atomic<unsigned> &) noexcept
    asm("__wrap_" HOSTED_ARM_SYMBOL);

bool wrap_arm(void *agent, std::atomic<unsigned> &event) noexcept {
  const bool progressed = real_arm(agent, event);
  if (!progressed && on_arm != nullptr) {
    auto &probe = *on_arm;
    if (--probe.arms_remaining == 0)
      on_arm = nullptr;

    probe.armed.release();
    // This first wait is test-only. It ensures the sticky signal is set
    // before the real run_loop can attempt to wait on it.
    if (probe.hold_before_driver_wait)
      event.wait(0, std::memory_order_acquire);
  }

  return progressed;
}

extern "C" auto real_aligned_new(std::size_t, std::align_val_t)
    -> void *asm("__real__ZnwmSt11align_val_t");
extern "C" auto wrap_aligned_new(std::size_t, std::align_val_t)
    -> void *asm("__wrap__ZnwmSt11align_val_t");

auto wrap_aligned_new(std::size_t size, std::align_val_t alignment) -> void * {
  ++count_aligned_allocations;

  if (fail_aligned_allocation)
    throw std::bad_alloc{};

  return real_aligned_new(size, alignment);
}
#endif

auto repl::query_parallel_scheduler_backend()
    -> std::shared_ptr<parallel_scheduler_backend> {
  return resource;
}

int main(int argc, char **argv) {
  const std::string_view mode = argc == 2 ? argv[1] : "coverage";
  if (mode == "startup-failure") {
    // The host trace injects EAGAIN for the second thread creation.
    try {
      ex::detail::parallel_pool pool(4, 64);
    } catch (const std::system_error &failure) {
      return failure.code() == std::errc::resource_unavailable_try_again ? 0
                                                                         : 1;
    }

    return 1;
  }

  const bool single = mode == "nested" || mode == "nested-events";
  const bool eight = mode == "nested-eight" || mode == "nested-delayed-eight";
  const std::size_t width = single ? 1 : eight ? 8 : 2;
  resource = std::make_shared<ex::detail::parallel_pool>(width, 64);

  auto sch = ex::get_parallel_scheduler();
  boost::ut::test("backend identity and forward progress") = [&] {
    boost::ut::expect(sch == ex::get_parallel_scheduler());
    boost::ut::expect(ex::get_forward_progress_guarantee(sch) ==
                      ex::forward_progress_guarantee::parallel);
  };
  if (mode == "overlap") {
    require(independent_agents(sch), "schedule did not use independent agents");
    boost::ut::test("overlap") = [&] { overlap(sch); };
  } else if (mode == "nested-events") {
    boost::ut::test("nested events") = [&] { nested_events(sch); };
  } else if (mode == "nested-two") {
    boost::ut::test("nested two") = [&] { nested_two(sch); };
  } else if (mode == "nested-eight") {
    boost::ut::test("nested eight workers") = [&] {
      nested_workers(sch, std::make_index_sequence<8>{});
    };
  } else if (mode == "nested-delayed-eight") {
    boost::ut::test("nested delayed eight workers") = [&] {
      nested_delayed_workers(sch, std::make_index_sequence<8>{});
    };
  } else if (mode == "nested") {
    boost::ut::test("nested") = [&] { nested(sch); };
  } else if (mode == "faults") {
    boost::ut::test("saturation") = [] { saturation(); };

    boost::ut::test("scratch and faults") = [] { scratch_and_faults(); };
  } else if (mode == "stress") {
    boost::ut::test("stress") = [&] { stress(sch); };
  } else if (mode == "erasure") {
    boost::ut::test("erased scheduler") = [] { erased_scheduler(); };
  } else if (mode == "coverage") {
    boost::ut::test("coverage seq") = [&] {
      coverage(sch, std::execution::seq);
    };
    boost::ut::test("coverage unseq") = [&] {
      coverage(sch, std::execution::unseq);
    };
    boost::ut::test("coverage par") = [&] {
      coverage(sch, std::execution::par);
    };
    boost::ut::test("coverage par_unseq") = [&] {
      coverage(sch, std::execution::par_unseq);
    };
    boost::ut::test("shape edges") = [&] { shape_edges(sch); };
    boost::ut::test("packet visibility") = [&] { packet_visibility(sch); };
    boost::ut::test("errors") = [&] { errors(sch); };
    boost::ut::test("copies") = [&] { copies(sch); };
    boost::ut::test("deleting receiver cases") = [&] {
      deleting_receiver_cases(sch);
    };
  } else {
    return 2;
  }

  const auto result = boost::ut::cfg<boost::ut::override>.run();

  resource->finish();
  resource->join();
  resource.reset();

  return result;
}
