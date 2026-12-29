#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <optional>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace {
namespace ex = flow::execution;
using namespace boost::ut;
using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());

struct worker {
  ex::run_loop loop;
  std::jthread driver{[this] { loop.run(); }};
  ~worker() { loop.finish(); }
};

struct places {
  scheduler a, b;
  auto query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return a;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_error_t>) const noexcept {
    return b;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_stopped_t>) const noexcept {
    return b;
  }
};

template <bool Stop> struct source {
  using sender_concept = ex::sender_tag;
  places where;
  bool second;
  places get_env() const noexcept { return where; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (Stop)
      return ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_stopped_t()>{};
    else
      return ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_error_t(long)>{};
  }

  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool second;
    void set_value() && noexcept {
      if (second) {
        if constexpr (Stop)
          ex::set_stopped(std::move(r));
        else
          ex::set_error(std::move(r), 42L);
      } else
        ex::set_value(std::move(r), 7);
    }
  };

  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(second ? where.b : where.a),
                       signal<R>{std::move(r), second});
  }
};

using branch = source<false>;

struct marker : ex::forwarding_query_t {};
struct observation {
  std::thread::id thread;
  std::optional<scheduler> start;
  int property;
  bool has_scheduler;
};

struct probe {
  template <class E> observation operator()(const E &e) const noexcept {
    observation result{
        std::this_thread::get_id(), {}, 0, requires { ex::get_scheduler(e); }};
    if constexpr (requires { ex::get_start_scheduler(e); })
      result.start.emplace(ex::get_start_scheduler(e));
    if constexpr (requires { e.query(marker{}); })
      result.property = e.query(marker{});
    return result;
  }
};

template <class S> void check(S s, worker &target, bool exact) {
  auto observed = ex::let_value(
      std::move(s), [](auto &...) { return ex::read_env(probe{}); });
  auto work = ex::write_env(std::move(observed), ex::prop{marker{}, 73});
  auto r = ex::sync_wait(std::move(work));
  expect(bool(r));
  if (!r)
    return;
  auto &o = std::get<0>(*r);
  expect(o.thread == target.driver.get_id());
  expect(o.has_scheduler && o.property == 73);
  if (exact)
    expect(o.start && *o.start == target.loop.get_scheduler());
  else
    expect(!o.start);
}

template <class F> void both(F f) {
  worker a, b;
  for (bool alt : {false, true}) {
    auto input = branch{{a.loop.get_scheduler(), b.loop.get_scheduler()}, alt};
    f(std::move(input), alt ? b : a, alt ? a : b);
  }
}

auto recover(branch s) {
  return ex::upon_error(s, [](long e) noexcept { return e; });
}

// Shared attributes must not use a proof valid for rvalues alone.
struct category_source : branch {
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::is_lvalue_reference_v<Self>)
      return ex::completion_signatures<ex::set_value_t(long)>{};
    else
      return ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_error_t(long)>{};
  }
  template <class R> auto connect(R r) & {
    return ex::connect(ex::continues_on(ex::just(42L), where.a), std::move(r));
  }
  using branch::connect;
};

struct packet {
  packet() = default;
  packet(packet &&) noexcept = default;
  packet(const packet &) { throw 17; }
};

template <bool Optional> void throwing_pack(worker &w) {
  packet p;
  auto s = ex::then(ex::schedule(w.loop.get_scheduler()),
                    [&]() noexcept -> const packet & { return p; });
  auto packed = [&] {
    if constexpr (Optional)
      return ex::stopped_as_optional(std::move(s));
    else
      return ex::into_variant(std::move(s));
  }();
  auto result = ex::let_error(
      ex::then(std::move(packed), [](auto &&) noexcept { return false; }),
      [&](std::exception_ptr &e) {
        bool correct = false;
        try {
          std::rethrow_exception(e);
        } catch (int n) {
          correct = n == 17;
        }
        return ex::then(ex::read_env(probe{}), [&, correct](observation o) {
          return correct && o.thread == w.driver.get_id() &&
                 o.start == w.loop.get_scheduler();
        });
      });
  auto r = ex::sync_wait(std::move(result));
  expect(r && std::get<0>(*r));
}
} // namespace

int main() {
  "variant merges distinct values without inventing a scheduler"_test = [] {
    both([](branch s, worker &target, worker &) {
      check(ex::into_variant(recover(s)), target, false);
      auto r = ex::sync_wait(ex::into_variant(recover(s)));
      expect(bool(r));
      if (r) {
        auto &v = std::get<0>(*r);
        if (s.second)
          expect(std::get<std::tuple<long>>(v) == std::tuple{42L});
        else
          expect(std::get<std::tuple<int>>(v) == std::tuple{7});
      }
    });
  };

  "variant preserves a conflict behind a single input key"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto c = ex::upon_error(s, [](long) noexcept { return 7; });
      check(ex::into_variant(std::move(c)), target, false);
    });
  };

  "optional merges value and stopped from different loops"_test = [] {
    both([](branch s, worker &target, worker &) {
      source<true> input{s.where, s.second};
      check(ex::stopped_as_optional(input), target, false);
      auto r = ex::sync_wait(ex::stopped_as_optional(input));
      expect(r && std::get<0>(*r) ==
                      (s.second ? std::optional<int>{} : std::optional{7}));
    });
  };

  "common replay before packing proves the target"_test = [] {
    both([](branch s, worker &, worker &other) {
      auto q = other.loop.get_scheduler();
      check(ex::into_variant(ex::continues_on(recover(s), q)), other, true);
      auto replay = ex::continues_on(source<true>{s.where, s.second}, q);
      check(ex::stopped_as_optional(std::move(replay)), other, true);
    });
  };

  "one throwing copy reports the value resource"_test = [] {
    worker w;
    throwing_pack<true>(w);
    throwing_pack<false>(w);
  };

  "dynamic replacements hide the caller on all three input channels"_test = [] {
    worker w;
    auto move = [q = w.loop.get_scheduler()](auto &...) {
      return ex::continues_on(ex::just(7), q);
    };
    check(ex::let_value(ex::just(1), move), w, false);
    check(ex::let_error(ex::just_error(2), move), w, false);
    check(ex::let_stopped(ex::just_stopped(), move), w, false);
  };

  "the factory is lazy and a nested conflict stays hidden"_test = [] {
    both([](branch s, worker &target, worker &) {
      int calls = 0;
      auto l = ex::let_value(ex::just(), [s, &calls] {
        ++calls;
        return ex::upon_error(s, [](long) noexcept { return 7; });
      });
      (void)ex::get_env(l);
      expect(calls == 0);
      check(ex::into_variant(std::move(l)), target, false);
      expect(calls == 1);
    });
  };

  "immediate replacement follows the exact input"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto l = ex::let_value(recover(s),
                             [](auto &v) noexcept { return ex::just(v); });
      check(std::move(l), target, true);
    });
  };

  "a hop after a dynamic replacement reestablishes a known target"_test = [] {
    worker a, b;
    auto l = ex::let_value(ex::just(), [&] {
      return ex::continues_on(ex::just(7), a.loop.get_scheduler());
    });
    check(ex::continues_on(std::move(l), b.loop.get_scheduler()), b, true);
  };

  "packing preserves the untouched value of a reachable let_error"_test = [] {
    worker a, b;
    branch s{{a.loop.get_scheduler(), b.loop.get_scheduler()}, false};
    auto pass = ex::let_error(s, [&](long &) {
      return ex::continues_on(ex::just_error(9), b.loop.get_scheduler());
    });
    check(ex::into_variant(std::move(pass)), a, true);
  };

  "an explicit start inside the nested sender still wins"_test = [] {
    worker a, b;
    auto dynamic = ex::let_value(ex::just(), [&] {
      return ex::continues_on(ex::just(7), a.loop.get_scheduler());
    });
    auto work = ex::let_value(std::move(dynamic), [&](int &) {
      return ex::write_env(
          ex::read_env(ex::get_start_scheduler),
          ex::prop{ex::get_start_scheduler, b.loop.get_scheduler()});
    });
    auto r = ex::sync_wait(std::move(work));
    expect(r && std::get<0>(*r) == b.loop.get_scheduler());
  };

  "different sender categories cannot prove a dynamic route"_test = [] {
    worker a, b;
    category_source s{
        {{a.loop.get_scheduler(), b.loop.get_scheduler()}, false}};
    auto l = ex::let_value(std::move(s), [&](auto &) {
      return ex::continues_on(ex::just(7), b.loop.get_scheduler());
    });
    check(ex::then(l, [](auto v) noexcept { return v; }), b, false);
    check(std::move(l), b, false);
  };

  "dynamic error and stop block inheritance in the next handler"_test = [] {
    worker w;
    auto q = w.loop.get_scheduler();
    auto inspect = [&](auto &...) { return ex::read_env(probe{}); };
    auto error = ex::let_value(
        ex::just(), [q] { return ex::continues_on(ex::just_error(7), q); });
    auto e = ex::sync_wait(ex::let_error(std::move(error), inspect));
    expect(e && !std::get<0>(*e).start &&
           std::get<0>(*e).thread == w.driver.get_id());
    auto stop = ex::let_value(
        ex::just(), [q] { return ex::continues_on(ex::just_stopped(), q); });
    auto t = ex::sync_wait(ex::let_stopped(std::move(stop), inspect));
    expect(t && !std::get<0>(*t).start &&
           std::get<0>(*t).thread == w.driver.get_id());
  };
}
