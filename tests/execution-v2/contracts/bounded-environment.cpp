#include "bounded-support.hpp"
#include <array>
#include <boost/ut.hpp>
#include <flow/execution/hosted.hpp>
#include <latch>
#include <limits>
#include <thread>

using namespace boost::ut;
using namespace test_support;

namespace {
struct no_connect {
  using sender_concept = ex::sender_tag;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
};
struct borrowed_source {
  using sender_concept = ex::sender_tag;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return channels<std::optional<int> &>{};
  }
};
using valid_next = decltype([] { return ex::just(std::optional<int>{}); });
using valid_process = decltype([](int &, std::size_t) { return ex::just(); });
template <class Item, class N, class P>
concept accepted = requires(N n, P p) {
  { ex::bounded_consume<Item>(n, p, 1) } -> ex::sender_in<ex::env<>>;
};
struct copy_only {
  copy_only(const copy_only &) = default;
  copy_only(copy_only &&) = delete;
  auto operator()() { return ex::just(std::optional<int>{}); }
  auto operator()(int &, std::size_t) { return ex::just(); }
};
static_assert(accepted<int, valid_next, valid_process>);
static_assert(!accepted<int, copy_only, valid_process>);
static_assert(!accepted<int, valid_next, copy_only>);
static_assert(!accepted<int, decltype([] { return 1; }), valid_process>);
static_assert(
    !accepted<int, decltype([] { return borrowed_source{}; }), valid_process>);
static_assert(
    !accepted<int, decltype([] { return ex::just(0); }), valid_process>);
static_assert(!accepted<int, valid_next, decltype([](int &, std::size_t) {
                          return ex::just(1);
                        })>);
static_assert(!accepted<int, valid_next, decltype([](int &, std::size_t) {
                          return no_connect{};
                        })>);
static_assert(!accepted<int, valid_next, decltype([](int &&, std::size_t) {
                          return ex::just();
                        })>);
static_assert(!ex::detail::consumption_owner<int *>);
struct throwing {
  throwing(throwing &&) noexcept(false);
};
static_assert(!ex::detail::consumption_owner<throwing>);

struct counts {
  int attempts{}, freed{}, fail{}, queries{};
  ex::inplace_stop_token child;
};
template <class T> struct allocator {
  using value_type = T;
  counts *log;
  explicit allocator(counts *p) noexcept : log(p) {}
  template <class U>
  allocator(const allocator<U> &other) noexcept : log(other.log) {}
  bool operator==(const allocator &) const = default;
  T *allocate(std::size_t n) {
    if (++log->attempts == log->fail)
      throw std::bad_alloc();
    return std::allocator<T>{}.allocate(n);
  }
  void deallocate(T *p, std::size_t n) noexcept {
    ++log->freed;
    std::allocator<T>{}.deallocate(p, n);
  }
};
struct local {};
struct property : ex::forwarding_query_t {};
struct environment {
  counts *log;
  int value = 11;
  auto query(ex::get_allocator_t) const noexcept {
    return allocator<std::byte>{log};
  }
  auto query(ex::get_scheduler_t) const noexcept {
    return ex::inline_scheduler{};
  }
  const int &query(property) const noexcept { return value; }
  bool query(local) const noexcept { return true; }
};
template <class E> struct destination : sink {
  E environment;
  E get_env() const noexcept { return environment; }
};

template <bool Pull> struct probe {
  using sender_concept = ex::sender_tag;
  counts *log;
  int value;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    if constexpr (requires(const E &e) { e.query(property{}); })
      return std::conditional_t<Pull, channels<std::optional<int>>,
                                channels<>>{};
    else
      return channels<bool>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    counts *log;
    int value;
    R receiver;
    void start() & noexcept {
      const auto env = ex::get_env(receiver);
      static_assert(!requires { env.query(local{}); });
      static_assert(std::same_as<decltype(ex::get_stop_token(env)),
                                 ex::inplace_stop_token>);
      static_assert(std::same_as<decltype(env.query(property{})), const int &>);
      const auto token = ex::get_stop_token(env);
      if (!log->queries)
        log->child = token;
      if (token != log->child || !token.stop_possible() ||
          token.stop_requested() || ex::get_allocator(env).log != log ||
          env.query(property{}) != 11 ||
          ex::get_scheduler(env) != ex::inline_scheduler{})
        std::terminate();
      ++log->queries;
      if constexpr (Pull)
        ex::set_value(std::move(receiver),
                      value < 256 ? std::optional<int>{value} : std::nullopt);
      else
        ex::set_value(std::move(receiver));
    }
  };
  auto connect(auto receiver) && {
    return operation{log, value, std::move(receiver)};
  }
};

struct route {
  using sender_concept = ex::sender_tag;
  bool stop;
  std::thread::id *ran;
  template <class Self, class E>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
  template <class R> struct operation {
    using operation_state_concept = ex::operation_state_tag;
    bool stop;
    std::thread::id *ran;
    R receiver;
    void start() & noexcept {
      *ran = std::this_thread::get_id();
      if (stop)
        ex::set_stopped(std::move(receiver));
      else
        ex::set_error(std::move(receiver), std::make_exception_ptr(17));
    }
  };
  auto connect(auto receiver) && {
    return operation{stop, ran, std::move(receiver)};
  }
};

struct route_sink {
  using receiver_concept = ex::receiver_tag;
  bool stop;
  std::thread::id *ran;
  std::latch *done;
  void set_value(auto) && noexcept { std::terminate(); }
  void set_stopped() && noexcept {
    if (!stop)
      std::terminate();
    finish();
  }
  void set_error(ex::consumption_error<std::exception_ptr> e) && noexcept {
    if (stop || e.index != 0 || !e.cause)
      std::terminate();
    finish();
  }
  void finish() noexcept {
    *ran = std::this_thread::get_id();
    done->count_down();
  }
};

struct blocker {
  using receiver_concept = ex::receiver_tag;
  std::latch &entered, &release;
  bool &busy;
  void set_value() && noexcept {
    entered.count_down();
    release.wait();
  }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(ex::fixed_pool_error error) && noexcept {
    if (error != ex::fixed_pool_error::busy)
      std::terminate();
    busy = true;
    entered.count_down();
  }
};
struct rejected {
  using receiver_concept = ex::receiver_tag;
  int *calls;
  void set_value(auto) && noexcept { std::terminate(); }
  void set_stopped() && noexcept { std::terminate(); }
  void set_error(ex::consumption_error<ex::fixed_pool_error> e) && noexcept {
    if (e.index == 1 && e.cause == ex::fixed_pool_error::queue_full)
      ++*calls;
  }
  void set_error(ex::consumption_error<std::exception_ptr>) && noexcept {
    std::terminate();
  }
};
} // namespace

int main() {
  "receiver allocator owns both allocations and failure never falls back"_test =
      [] {
        auto check = []<class E>(int fail) {
          counts log{.fail = fail, .child = {}};
          environment env{&log};
          observation out;
          int pulls = 0;
          auto sender = ex::bounded_consume<int>(
              [&] { return probe<true>{&log, pulls++}; },
              [&](int &item, std::size_t) { return probe<false>{&log, item}; },
              4);
          static_assert(!ex::sender_in<decltype(sender), ex::env<>>);
          try {
            auto op =
                ex::connect(std::move(sender), destination<E>{{&out, {}}, env});
            expect(!fail && log.attempts == 2 && !pulls);
            ex::start(op);
            expect(log.attempts == 2 && log.queries == 513 &&
                   out.report.completed == 256u);
          } catch (const std::bad_alloc &) {
            expect(fail && log.attempts == fail && !pulls && !out.terminals);
          }
          expect(log.freed == (fail ? fail - 1 : 2));
        };
        for (int fail : {0, 1, 2}) {
          check.template operator()<environment>(fail);
          check.template operator()<const environment &>(fail);
        }
      };

  "external slots leave only the control on the receiver allocator"_test = [] {
    counts log{.child = {}};
    observation out;
    using R = destination<environment>;
    auto make = [&](ex::consumption_storage *storage) {
      return ex::bounded_consume<int>(
          [] { return inline_next<int>{{}}; },
          [](int &, std::size_t) { return inline_process{}; },
          ex::consumption_limits{1, 1, 1, 0, storage});
    };
    const auto layout = make(nullptr).slot_requirements<R>();
    std::vector<std::byte> bytes(layout.bytes + layout.alignment);
    void *base = bytes.data();
    auto space = bytes.size();
    std::align(layout.alignment, layout.bytes, base, space);
    ex::consumption_storage storage(
        {static_cast<std::byte *>(base), layout.bytes});
    {
      auto op = ex::connect(make(&storage), R{{&out, {}}, {&log}});
      ex::start(op);
      expect(storage.busy() && log.attempts == 1 && out.terminals == 1);
    }
    expect(!storage.busy() && log.freed == 1);
  };

  "storage and next-start arithmetic reject wraparound"_test = [] {
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    expect(!ex::detail::consumption_fits(2, max));
    expect(ex::detail::consumption_fits(65536, 1));
    expect(!ex::detail::consumption_can_pull({max, max, max, max, 1}));
    expect(ex::detail::consumption_can_pull(
        {max - 1, max - 1, max - 1, max - 1, 1}));
  };

  "process factory cancellation and callback self-retirement"_test = [] {
    std::stop_source stop;
    observation out;
    int pulls = 0;
    std::atomic<int> retired{};
    auto sender =
        ex::bounded_consume<int>([&] { return inline_next<int>{++pulls}; },
                                 [&](int &, std::size_t index) {
                                   if (index == 1)
                                     stop.request_stop();
                                   return cancelled_process{&retired};
                                 },
                                 3);
    auto op = ex::connect(std::move(sender), sink{&out, stop.get_token()});
    ex::start(op);
    expect(pulls == 2 && retired == 2 &&
           out.outcome == observation::kind::stopped);
  };

  "a destroyed external stop source leaves child registration safe"_test = [] {
    std::optional<std::stop_source> stop(std::in_place);
    observation out;
    int pulls = 0;
    completion_gate gate;
    auto op = ex::connect(
        ex::bounded_consume<int>(
            [&] {
              return inline_next<int>{pulls++ ? std::nullopt
                                              : std::optional<int>{1}};
            },
            [&](int &, std::size_t) { return gated_process{&gate, nullptr}; },
            1),
        sink{&out, stop->get_token()});
    ex::start(op);
    stop.reset();
    expect(gate.complete_one() && out.terminals == 1 &&
           out.report.completed == 1u);
  };

  "error and independent stopped cross both execution contexts"_test = [] {
    for (bool stop : {false, true}) {
      ex::hosted_run_loop cpu, output;
      std::jthread a([&] { cpu.run(); }), b([&] { output.run(); });
      std::thread::id first, last;
      std::latch done(1);
      int pulls = 0;
      auto process = [&](int &, std::size_t) {
        return ex::continues_on(
            ex::starts_on(cpu.get_scheduler(), route{stop, &first}),
            output.get_scheduler());
      };
      auto op = ex::connect(
          ex::bounded_consume<int>([&] { return inline_next<int>{++pulls}; },
                                   process, 1),
          route_sink{stop, &last, &done});
      ex::start(op);
      done.wait();
      cpu.finish();
      output.finish();
      expect(pulls == 1 && first == a.get_id() && last == b.get_id() &&
             first != last);
    }
  };

  "real queue rejection closes admission without replay and drains the queued child"_test =
      [] {
        ex::fixed_thread_pool pool(1, 1);
        auto scheduler = pool.get_scheduler();
        // The worker can hold the publication mutex during startup. Only
        // the empty test fixture can be busy here. As in
        // pool_capacity_and_stop, require an actual worker entry before testing
        // queue capacity.
        for (int setup = 0; setup != 128; ++setup) {
          std::latch entered(1), release(1);
          bool busy = false;
          auto active = ex::connect(ex::schedule(scheduler),
                                    blocker{entered, release, busy});
          ex::start(active);
          entered.wait();
          if (busy) {
            std::this_thread::yield();
            continue;
          }
          int pulls = 0, calls = 0;
          auto op = ex::connect(
              ex::bounded_consume<int>(
                  [&] { return inline_next<int>{++pulls}; },
                  [&](int &, std::size_t) { return ex::schedule(scheduler); },
                  3),
              rejected{&calls});
          ex::start(op);
          expect(pulls == 2 && calls == 0);
          release.count_down();
          pool.finish();
          pool.join();
          expect(pulls == 2 && calls == 1);
          return;
        }
        expect(false) << "could not occupy the pool worker";
      };
}
