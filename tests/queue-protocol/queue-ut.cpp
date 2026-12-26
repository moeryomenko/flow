#ifdef FLOW_QUEUE_PROBES
#include "probes.hpp"
#endif
#include <flow/ext/queue.hpp>
#if defined(FLOW_QUEUE_PROBES) != defined(FLOW_QUEUE_PROBE_HEADER)
#error "Wrong bounded_queue header for this test target"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <boost/ut.hpp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace ex = flow::native_detail;
using Q = flow::bounded_queue<int>;
using status = flow::queue_status;
using boost::ut::expect;
enum class outcome : std::uint8_t {
  none,
  value,
  pushed,
  closed,
  stopped,
  failure,
  delivery,
  exception
};
struct result {
  outcome kind{};
  int value{};
  int calls{};
  bool committed{};
  void record(outcome k) noexcept {
    kind = k;
    ++calls;
  }
  bool is(outcome k) const { return calls == 1 && kind == k; }
};
template <class S> struct env {
  S scheduler;
  flow::inplace_stop_token stop;
  auto query(ex::get_scheduler_t) const noexcept { return scheduler; }
  auto query(flow::get_stop_token_t) const noexcept { return stop; }
};
template <class S = ex::inline_scheduler> struct recv {
  using receiver_concept = ex::receiver_t;
  result *out;
  env<S> e{};
  auto get_env() const noexcept { return e; }
  void set_value() && noexcept { out->record(outcome::pushed); }
  void set_value(int &&x) && noexcept {
    out->value = x;
    out->record(outcome::value);
  }
  void set_error(status s) && noexcept {
    out->record(s == status::closed ? outcome::closed : outcome::failure);
  }
  void set_error(flow::queue_delivery_error err) && noexcept {
    out->committed = err.committed;
    out->record(err.cause == flow::queue_delivery_cause::scheduler_stop
                    ? outcome::delivery
                    : outcome::failure);
  }
  void set_error(flow::queue_resource_error) && noexcept {
    out->record(outcome::failure);
  }
  void set_error(const std::exception_ptr &) && noexcept {
    out->record(outcome::exception);
  }
  void set_stopped() && noexcept { out->record(outcome::stopped); }
};

struct item {
  int value;
  // Only moves on the thread performing the claim or refill can fail.
  static inline thread_local std::array<bool, 5> fail_move{};
  struct move_error : std::exception {};
  explicit item(int v) noexcept : value(v) {}
  item(item &&x) : value(x.value) {
    if (std::exchange(fail_move.at(value), false)) {
      throw move_error{};
    }
  }
};
struct item_recv : recv<> {
  using recv<>::set_value;
  void set_value(item &&) && noexcept { out->record(outcome::value); }
};
#ifdef FLOW_QUEUE_PROBES
using probe::gate;
using probe::notifications;
void aba(bool writer) {
  Q q(1);
  if (writer)
    expect(q.push(0));
  notifications = 0;
  gate first, second, returned;
  std::optional<int> x, y;
  auto call = [&](gate &g, gate *end, int v, std::optional<int> &result) {
    probe::before = &g;
    probe::after = end;
    if (writer)
      result = q.push(v) ? v : -1;
    else
      result = q.pop();
  };
  std::jthread a([&] { call(first, &returned, 11, x); });
  first.await();
  const unsigned wanted = writer ? 2 : 1;
  expect(first.wanted == wanted && first.current() == wanted);
  if (writer)
    expect(q.pop() == 0);
  else
    expect(q.push(0));
  expect(first.current() == 0u);
  if (writer)
    expect(q.push(1));
  else
    expect(q.pop() == 0);
  std::jthread b([&] { call(second, nullptr, 12, y); });
  second.await();
  expect(first.current() == wanted && second.wanted == wanted &&
         notifications == 1u);
  // A missed the entire first pulse. B has rearmed the same predicate.
  if (writer)
    expect(q.pop() == 1);
  else
    expect(q.push(2));
  expect(first.current() == 0u && notifications == 2u);
  first.release();
  returned.await();
  returned.release();
  a.join();
  if (writer)
    expect(q.pop() == 11);
  else
    expect(q.push(3));
  second.release();
  b.join();
  expect(x == (writer ? 11 : 2) && y == (writer ? 12 : 3));
  if (writer)
    expect(q.pop() == 12);
  q.close();
}
void flip(bool writer) {
  Q q(1);
  if (writer)
    expect(q.push(1));
  gate a, b, relock;
  std::optional<int> val;
  bool pushed = false;
  auto read = [&] { val = q.pop(); };
  auto write = [&] { pushed = q.push(7); };
  std::jthread t([&] {
    probe::before = &a;
    probe::after = &relock;
    if (writer)
      write();
    else
      read();
  });
  a.await();
  if (writer)
    expect(q.pop() == 1);
  else
    expect(q.push(4));
  std::jthread u([&] {
    probe::before = &b;
    if (writer)
      read();
    else
      write();
  });
  b.await();
  expect(a.current() == b.wanted && b.wanted != a.wanted);
  a.release(); // wait observes the opposite relaxed arm
  relock.await();
  expect(a.current() == b.wanted);
  relock.release();
  t.join();
  expect(b.current() == 0u);
  b.release();
  u.join();
  expect(pushed && val == (writer ? 7 : 4));
  q.close();
  if (!writer)
    expect(q.pop() == 7);
  expect(!q.pop());
}

void mixed(bool writer, bool cancel) {
  Q q(1);
  if (writer)
    expect(q.push(1));
  gate g;
  notifications = 0;
  int answer = -1;
  std::jthread t([&] {
    probe::before = &g;
    answer = writer ? int(q.push(3)) : q.pop().value_or(-1);
  });
  g.await();
  flow::inplace_stop_source source;
  result out;
  auto r = recv<>{&out, {{}, source.get_token()}};
  auto run = [&](auto sender) {
    auto op = ex::connect(std::move(sender), r);
    ex::start(op);
    if (writer)
      expect(q.try_pop() == std::unexpected(status::busy_async));
    else
      expect(q.try_push(4) == status::busy_async);
    if (cancel)
      expect(source.request_stop());
    else if (writer)
      expect(q.pop() == 1);
    else
      expect(q.push(2));
    expect(out.is(cancel   ? outcome::stopped
                  : writer ? outcome::pushed
                           : outcome::value));
    if (!cancel && !writer)
      expect(out.value == 2);
    expect(g.current() == g.wanted && notifications == 0u);
    if (writer)
      expect(q.try_pop() == (cancel ? 1 : 2));
    else
      expect(q.try_push(5) == status::success);
    expect(g.current() == 0u && notifications == 1u);
  };
  if (writer)
    run(q.async_push(2));
  else
    run(q.async_pop());
  g.release();
  t.join();
  expect(answer == (writer ? 1 : 5));
  q.close();
  if (writer)
    expect(q.pop() == 3);
  expect(!q.pop());
}
#endif
} // namespace

int main() {
  using namespace boost::ut;
#ifdef FLOW_QUEUE_PROBES
  "readable ABA"_test = [] { aba(false); };
  "writable ABA"_test = [] { aba(true); };
  "lost race on relock must rearm then observe close"_test = [] {
    for (bool writer : {false, true}) {
      Q q(1);
      if (writer)
        expect(q.push(0));
      notifications = 0;
      gate first, returned, again;
      bool closed = false;
      std::jthread t([&] {
        probe::before = &first;
        probe::after = &returned;
        probe::next_before = &again;
        closed = writer ? !q.push(5) : !q.pop();
      });
      first.await();
      if (writer)
        expect(q.pop() == 0);
      else
        expect(q.push(4));
      first.release();
      returned.await();
      // A third party consumes the newly available slot or item.
      if (writer)
        expect(q.push(6));
      else
        expect(q.pop() == 4);
      returned.release();
      again.await();
      expect(again.current() == first.wanted && notifications == 1u);
      q.close();
      expect(again.current() == 0u && notifications == 2u);
      again.release();
      t.join();
      expect(closed);
      if (writer)
        expect(q.pop() == 6);
      expect(!q.pop());
    }
  };
  "R to W"_test = [] { flip(false); };
  "W to R"_test = [] { flip(true); };
  "sync and async handoff refill and cancellation"_test = [] {
    for (bool writer : {false, true})
      for (bool cancel : {false, true})
        mixed(writer, cancel);
  };
  "close between unlock and wait with two sync and one async"_test = [] {
    for (bool writer : {false, true}) {
      Q q(1);
      if (writer)
        expect(q.push(1));
      gate gates[2];
      bool ok[2]{};
      auto task = [&](int i) {
        probe::before = &gates[i];
        ok[i] = writer ? !q.push(5) : !q.pop();
      };
      notifications = 0;
      std::jthread t(task, 0), u(task, 1);
      for (auto &g : gates)
        g.await();
      result out;
      auto run = [&](auto s) {
        auto op = ex::connect(std::move(s), recv<>{&out});
        ex::start(op);
        q.close();
        q.close();
        expect(out.is(outcome::closed));
      };
      if (writer)
        run(q.async_push(2));
      else
        run(q.async_pop());
      expect(notifications == 1u && gates[0].current() == 0u);
      for (auto &g : gates)
        g.release();
      t.join();
      u.join();
      expect(ok[0] && ok[1]);
      if (writer)
        expect(q.pop() == 1);
      expect(!q.pop());
    }
  };
  "stop between registration and publish"_test = [] {
    Q q(1);
    flow::inplace_stop_source src;
    result out;
    auto op = ex::connect(q.async_push(8), recv<>{&out, {{}, src.get_token()}});
    gate g;
    std::jthread t([&] {
      probe::registration = &g;
      ex::start(op);
    });
    g.await();
    expect(src.request_stop());
    q.close();
    g.release();
    t.join();
    expect(out.is(outcome::stopped) && !q.pop());
  };
  "stop after ready before callback reset"_test = [] {
    for (bool close_first : {false, true}) {
      Q q(1);
      flow::inplace_stop_source src;
      result out;
      auto op = ex::connect(q.async_pop(), recv<>{&out, {{}, src.get_token()}});
      ex::start(op);
      gate g;
      std::jthread t([&] {
        probe::dispatch = &g;
        if (close_first)
          q.close();
        else
          q.push(9);
      });
      g.await();
      expect(src.request_stop());
      g.release();
      t.join();
      q.close();
      expect(close_first ? out.is(outcome::closed)
                         : out.is(outcome::value) && out.value == 9);
      expect(!q.pop());
    }
  };
  "throwing claim retires the slot and wakes a registered writer"_test = [] {
    for (bool nonblocking : {false, true}) {
      flow::bounded_queue<item> q(1);
      expect(q.emplace(1));
      gate g;
      bool pushed = false;
      std::jthread writer([&] {
        probe::before = &g;
        pushed = q.emplace(2);
      });
      g.await();
      expect(g.current() == 2u);
      notifications = 0;
      item::fail_move[1] = true;
      bool caught = false;
      try {
        if (nonblocking) {
          [[maybe_unused]] auto unexpected_result = q.try_pop();
        } else {
          [[maybe_unused]] auto unexpected_result = q.pop();
        }
      } catch (const item::move_error &) {
        caught = true;
      }
      expect(caught && !item::fail_move[1]);
      expect(g.current() == 0u && notifications == 1u);
      g.release();
      writer.join();
      q.close();
      auto last = q.pop();
      expect(pushed && last && last->value == 2 && !q.pop());
    }
  };
  "refill wakes a writer only when no producer succeeds"_test = [] {
    for (bool partial : {true, false}) {
      flow::bounded_queue<item> q(1);
      expect(q.emplace(1));
      gate g;
      bool ok = false;
      std::jthread t([&] {
        probe::before = &g;
        ok = q.emplace(3);
      });
      g.await();
      result a, b;
      auto x = ex::connect(q.async_emplace(2), item_recv{{&a}});
      auto y = ex::connect(q.async_emplace(4), item_recv{{&b}});
      ex::start(x);
      ex::start(y);
      item::fail_move[2] = true;
      item::fail_move[4] = !partial;
      notifications = 0;
      auto first = q.pop();
      expect(first && first->value == 1);
      expect(!item::fail_move[2] && !item::fail_move[4] &&
             a.is(outcome::exception));
      expect(b.is(partial ? outcome::pushed : outcome::exception));
      if (partial) {
        expect(notifications == 0u && g.current() == 2u);
        auto second = q.pop();
        expect(second && second->value == 4);
      }
      expect(notifications == 1u && g.current() == 0u);
      g.release();
      t.join();
      q.close();
      auto last = q.pop();
      expect(ok && last && last->value == 3 && !q.pop());
    }
  };
#else
  "throwing claim still refills from an async writer"_test = [] {
    flow::bounded_queue<item> q(1);
    expect(q.emplace(1));
    result out;
    auto writer = ex::connect(q.async_emplace(2), item_recv{{&out}});
    ex::start(writer);
    expect(out.calls == 0);
    item::fail_move[1] = true;
    bool caught = false;
    try {
      (void)q.pop();
    } catch (const item::move_error &) {
      caught = true;
    }
    q.close();
    auto last = q.pop();
    expect(caught && out.is(outcome::pushed));
    expect(last && last->value == 2 && !q.pop());
  };
  "inline receiver reenters and releases its operation"_test = [] {
    Q q(1);
    result r;
    std::function<void()> release;
    struct self_receiver : recv<> {
      Q *owner;
      std::function<void()> *destroy;
      void set_value(int &&x) && noexcept {
        out->value = x;
        out->record(owner->try_push(22) == status::success ? outcome::value
                                                           : outcome::failure);
        (*destroy)();
      }
    };
    using op_t =
        decltype(ex::connect(q.async_pop(), self_receiver{{&r}, &q, &release}));
    struct connection {
      Q &queue;
      self_receiver receiver;
      operator op_t() && {
        return ex::connect(queue.async_pop(), std::move(receiver));
      }
    };
    std::optional<op_t> op;
    op.emplace(connection{q, self_receiver{{&r}, &q, &release}});
    release = [&] { op.reset(); };
    ex::start(*op);
    expect(q.push(21));
    q.close();
    expect(!op && r.is(outcome::value) && r.value == 21 && q.pop() == 22 &&
           !q.pop());
  };
  "delayed committed delivery survives stop and close"_test = [] {
    Q q(1);
    ex::manual_execution_context ctx;
    auto scheduler = ctx.get_scheduler();
    flow::inplace_stop_source source;
    result out;
    auto op = ex::connect(
        q.async_pop(),
        recv<decltype(scheduler)>{&out, {scheduler, source.get_token()}});
    ex::start(op);
    expect(q.push(14) && out.calls == 0);
    expect(source.request_stop());
    q.close();
    expect(!q.pop() && out.calls == 0);
    expect(ctx.run_one());
    expect(out.is(outcome::value) && out.value == 14 && !ctx.run_one());
    ctx.finish();
  };
  "scheduler stop preserves committed flag"_test = [] {
    for (bool commit : {false, true}) {
      Q q(1);
      ex::manual_execution_context ctx;
      auto scheduler = ctx.get_scheduler();
      ctx.finish();
      if (commit)
        expect(q.push(5));
      q.close();
      result out;
      auto op = ex::connect(q.async_pop(),
                            recv<decltype(scheduler)>{&out, {scheduler, {}}});
      ex::start(op);
      expect(out.is(outcome::delivery) && out.committed == commit && !q.pop());
    }
  };
  "cancel head middle or tail then append and complete in FIFO order"_test =
      [] {
        for (bool writer : {false, true}) {
          for (int removed = 0; removed < 3; ++removed) {
            Q q(1);
            if (writer)
              expect(q.push(0));
            flow::inplace_stop_source source;
            std::array<result, 4> out{};
            auto run = [&](auto make_sender) {
              auto connect_at = [&](int i) {
                auto token = i == removed ? source.get_token()
                                          : flow::inplace_stop_token{};
                return ex::connect(make_sender(i + 1),
                                   recv<>{&out[i], {{}, token}});
              };
              auto a = connect_at(0);
              auto b = connect_at(1);
              auto c = connect_at(2);
              ex::start(a);
              ex::start(b);
              ex::start(c);
              expect(source.request_stop() &&
                     out[removed].is(outcome::stopped));
              auto d = connect_at(3);
              ex::start(d);
              int previous = 0;
              for (int i = 0; i < 4; ++i) {
                if (i == removed)
                  continue;
                if (writer) {
                  expect(q.pop() == previous);
                  previous = i + 1;
                } else {
                  expect(q.push(i + 1));
                  expect(out[i].value == i + 1);
                }
              }
              q.close();
              if (writer)
                expect(q.pop() == 4);
              expect(!q.pop());
              for (int i = 0; i < 4; ++i)
                expect(out[i].is(i == removed ? outcome::stopped
                                 : writer     ? outcome::pushed
                                              : outcome::value));
            };
            if (writer)
              run([&](int v) { return q.async_push(v); });
            else
              run([&](int) { return q.async_pop(); });
          }
        }
      };
  "stop and close preserve the first terminal outcome"_test = [] {
    for (bool stop_first : {false, true}) {
      Q q(1);
      flow::inplace_stop_source source;
      result out;
      auto op =
          ex::connect(q.async_pop(), recv<>{&out, {{}, source.get_token()}});
      ex::start(op);
      if (!stop_first)
        q.close();
      expect(source.request_stop());
      q.close();
      expect(out.is(stop_first ? outcome::stopped : outcome::closed));
      expect(!q.push(5) && !q.pop());
    }
  };
  "stop versus close has one terminal signal"_test = [] {
    for (int i = 0; i < 100; ++i) {
      Q q(1);
      flow::inplace_stop_source src;
      result r;
      auto op = ex::connect(q.async_pop(), recv<>{&r, {{}, src.get_token()}});
      ex::start(op);
      std::barrier both(2);
      std::jthread t([&] {
        both.arrive_and_wait();
        src.request_stop();
      });
      both.arrive_and_wait();
      q.close();
      t.join();
      expect(r.is(outcome::closed) || r.is(outcome::stopped));
    }
  };
  "wrap and drain non power of two"_test = [] {
    for (int k : {1, 2, 3, 7}) {
      Q q(k);
      for (int i = 0; i < k; ++i)
        expect(q.push(i));
      bool fifo = true;
      for (int i = 0; i < 4096; ++i) {
        fifo &= q.pop() == i;
        fifo &= q.push(i + k);
      }
      q.close();
      for (int i = 0; i < k; ++i)
        fifo &= q.pop() == 4096 + i;
      expect(fifo && !q.pop() && !q.push(5));
    }
  };
  "unique IDs and per-producer FIFO with one reader"_test = [] {
    for (int p : {1, 2}) {
      for (int c : {1, 2}) {
        for (int k : {1, 2, 3, 7, 64}) {
          // Include the two transfer lengths that stalled in Release.
          int n = 4000;
          if (p == 1 && c == 1 && k == 1)
            n = 20000;
          if (p == 1 && c == 2 && k == 3)
            n = 30000;
          std::fprintf(stderr, "stress P=%d C=%d K=%d N=%d\n", p, c, k, n);
          Q q(k);
          std::array<std::vector<int>, 2> ids;
          std::barrier start(p + c);
          std::vector<std::jthread> readers, writers;
          for (int i = 0; i < c; ++i)
            readers.emplace_back([&, i] {
              start.arrive_and_wait();
              while (auto x = q.pop())
                ids[i].push_back(*x);
            });
          for (int i = 0; i < p; ++i)
            writers.emplace_back([&, i] {
              start.arrive_and_wait();
              for (int j = 0; j < n; ++j)
                if (!q.push(i * n + j))
                  std::abort();
            });
          writers.clear();
          q.close();
          readers.clear();

          std::array<int, 2> next{};
          std::vector<unsigned char> seen(p * n);
          bool ok = true;
          for (const auto &stream : ids) {
            for (int id : stream) {
              if (id < 0 || id >= p * n || seen[id]++) {
                ok = false;
                continue;
              }
              if (c == 1 && id % n != next[id / n]++)
                ok = false;
            }
          }
          expect(ok && std::ranges::all_of(
                           seen, [](auto count) { return count == 1; }));
          expect(!q.pop());
        }
      }
    }
  };
#endif
}
