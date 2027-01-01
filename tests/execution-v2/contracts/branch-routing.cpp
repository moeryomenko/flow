#include "route-fixture.hpp"
#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <thread>
#include <tuple>
#include <utility>

namespace {
using namespace routing;
using namespace boost::ut;
using value = ex::set_value_t;
using error = ex::set_error_t;
using stopped = ex::set_stopped_t;
using failure = error(std::exception_ptr);

template <class S, class... Sig>
concept shared = requires(const S &s, const parent_env &e) {
  ex::get_env(s).shared_scheduler(ex::detail::shared_route<Sig...>{}, e);
};

template <class S, class Sig>
concept has_route = requires(const S &s, const parent_env &e) {
  ex::get_env(s).query(ex::signature_scheduler_t<Sig>{}, e);
};

struct delegate {
  using scheduler_concept = ex::scheduler_tag;
  scheduler stored, target;
  bool operator==(const delegate &) const noexcept = default;
  auto schedule() const noexcept { return ex::schedule(target); }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::get_forward_progress_guarantee(target);
  }
  delegate query(ex::get_completion_scheduler_t<value>) const noexcept {
    return {target, target};
  }
};

struct destination : ex::forwarding_query_t {};
struct redirect : ex::default_domain {
  using transfer =
      decltype(ex::continues_on(ex::just(7), std::declval<scheduler>()));
  template <class E>
  static auto transform_sender(ex::start_t, transfer, const E &e) {
    return ex::continues_on(ex::just(7), e.query(destination{}));
  }
};
struct rewrite : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::if_then_else_t>
  static auto transform_sender(ex::start_t, S &&, const E &) {
    return ex::just(99);
  }
};
template <class S, class E> void masked(const S &s, const E &e) {
  auto attrs = ex::get_env(s);
  static_assert(!requires { ex::get_completion_scheduler<value>(attrs, e); });
  static_assert(
      !requires { attrs.query(ex::signature_scheduler_t<value(int)>{}, e); });
}
constexpr auto common = ex::get_completion_scheduler<value>;
template <class S>
concept publishes =
    requires(const S &s, const parent_env &e) { common(ex::get_env(s), e); };
template <class S, class T>
concept exact = requires(const S &s, const parent_env &e) {
  ex::get_env(s).query(ex::signature_scheduler_t<value(T)>{}, e);
};
} // namespace

int main() {
  using namespace routing;
  using namespace boost::ut;
  "B1 inline arms share the predecessor"_test = [] {
    worker a, b;
    auto s = ex::continues_on(ex::just(7), a.loop.get_scheduler()) |
             ex::if_then_else([](int v) { return v > 0; },
                              ex::then([](int v) { return v + 1; }),
                              ex::then([](int v) { return v - 1; }));
    parent_env e{ex::get_start_scheduler, b.loop.get_scheduler()};
    static_assert(publishes<decltype(s)>);
    expect(common(ex::get_env(s), e) == a.loop.get_scheduler());
    check(std::move(s), a, true);
  };

  "B2 terminal transfers retain distinct exact keys"_test = [] {
    worker a, b, parent;
    const auto sa = a.loop.get_scheduler(), sb = b.loop.get_scheduler();
    const parent_env e{ex::get_start_scheduler, parent.loop.get_scheduler()};
    for (bool pick : {true, false}) {
      auto s = ex::if_then_else(
          ex::just(pick), [](bool x) { return x; },
          ex::then([](bool) { return 1; }) | ex::continues_on(sa),
          ex::then([](bool) { return 2L; }) | ex::continues_on(sb));
      static_assert(!publishes<decltype(s)>);
      static_assert(exact<decltype(s), int> && exact<decltype(s), long>);
      static_assert(!shared<decltype(s), value(int), value(long)>);
      auto attrs = ex::get_env(s);
      expect(attrs.query(ex::signature_scheduler_t<value(int)>{}, e) == sa);
      expect(attrs.query(ex::signature_scheduler_t<value(long)>{}, e) == sb);
      auto next = ex::let_value(std::move(s),
                                [](auto &) { return ex::read_env(probe{}); });
      auto r = ex::sync_wait(ex::write_env(std::move(next), e));
      expect(bool(r));
      if (r) {
        const auto &o = std::get<0>(*r);
        expect(o.start && *o.start == (pick ? sa : sb));
        expect(o.thread == (pick ? a : b).driver.get_id());
      }
    }
  };

  "B3 same key at two sites masks parent start scheduler"_test = [] {
    worker a, b, parent;
    const parent_env e{ex::get_start_scheduler, parent.loop.get_scheduler()};
    for (bool pick : {true, false}) {
      auto s = ex::just(7) |
               ex::if_then_else([pick](int) { return pick; },
                                ex::continues_on(a.loop.get_scheduler()),
                                ex::continues_on(b.loop.get_scheduler()));
      static_assert(!publishes<decltype(s)> && !exact<decltype(s), int>);
      static_assert(!reads_start<decltype(s)>);
      auto next = ex::let_value(std::move(s),
                                [](int &) { return ex::read_env(probe{}); });
      auto r = ex::sync_wait(ex::write_env(std::move(next), e));
      expect(r && !std::get<0>(*r).start);
      expect(r && std::get<0>(*r).thread == (pick ? a : b).driver.get_id());
    }
  };

  "B4 receiver rewrite suppresses the original route"_test = [] {
    worker a;
    auto s = ex::continues_on(ex::just(1), a.loop.get_scheduler()) |
             ex::if_then_else([](int) { return true; },
                              ex::then([](int i) { return i; }),
                              ex::then([](int i) { return -i; }));
    auto e = ex::prop{ex::get_domain, rewrite{}};
    masked(s, e);
    auto r = ex::sync_wait(ex::write_env(std::move(s), e));
    expect(r && std::get<0>(*r) == 99);
  };
  "B5 opaque factory cannot lend its parent scheduler"_test = [] {
    worker a, b;
    auto s = ex::just(7) |
             ex::if_then_else([](int) { return true; },
                              [site = a.loop.get_scheduler()](auto seed) {
                                return ex::continues_on(std::move(seed), site);
                              },
                              ex::then([](int n) { return n; }));
    static_assert(!publishes<decltype(s)> && !exact<decltype(s), int>);
    static_assert(!reads_start<decltype(s)>);
    auto next = ex::let_value(std::move(s),
                              [](int &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait(
        ex::write_env(std::move(next), parent_env{ex::get_start_scheduler,
                                                  b.loop.get_scheduler()}));
    expect(r && !std::get<0>(*r).start &&
           std::get<0>(*r).thread == a.driver.get_id());
  };

  "B6 inline arms preserve different input sites after recovery"_test = [] {
    both([](branch input, worker &target, worker &other) {
      auto identity = ex::then([](auto v) noexcept { return v; });
      const auto a = input.where.a, b = input.where.b;
      auto s = recover(input) | ex::if_then_else([](auto x) { return x < 10; },
                                                 identity, identity);
      static_assert(!publishes<decltype(s)>);
      static_assert(exact<decltype(s), int> && exact<decltype(s), long>);
      const parent_env e{ex::get_start_scheduler, other.loop.get_scheduler()};
      static_assert(!shared<decltype(s), value(int), value(long)>);
      auto attrs = ex::get_env(s);
      expect(attrs.query(ex::signature_scheduler_t<value(int)>{}, e) == a);
      expect(attrs.query(ex::signature_scheduler_t<value(long)>{}, e) == b);
      check(std::move(s), target, true);
    });
  };

  "B7 a single inline site covers a whole group and setup errors"_test = [] {
    worker a, b;
    auto sa = a.loop.get_scheduler(), sb = b.loop.get_scheduler();
    const parent_env e{ex::get_start_scheduler, sb};
    auto s = branch{{sa, sb}, false} |
             ex::if_then_else([](int) -> bool { throw 7; },
                              ex::then([](int v) { return v; }),
                              ex::then([](int v) { return long(v); }));
    auto attrs = ex::get_env(s);
    static_assert(shared<decltype(s), value(int), value(long), failure>);
    static_assert(!shared<decltype(s), value(int), value(double)>);
    static_assert(!shared<decltype(s), failure, error(long)>);
    expect(attrs.shared_scheduler(
               ex::detail::shared_route<value(int), value(long), failure>{},
               e) == sa);
    expect(attrs.query(ex::signature_scheduler_t<failure>{}, e) == sa);
    expect(attrs.query(ex::signature_scheduler_t<error(long)>{}, e) == sb);
    auto recovered = ex::let_error(
        std::move(s), [](auto &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait_with_variant(ex::write_env(std::move(recovered), e));
    expect(r && std::holds_alternative<std::tuple<observation>>(*r));
    if (r && std::holds_alternative<std::tuple<observation>>(*r)) {
      const auto &o = std::get<0>(std::get<std::tuple<observation>>(*r));
      expect(o.start && *o.start == sa && o.thread == a.driver.get_id());
    }
    auto pass = source<true>{{sa, sb}, true} |
                ex::if_then_else([](int) { return true; }, ex::then([](int) {}),
                                 ex::then([](int) {}));
    expect(ex::get_env(pass).query(ex::signature_scheduler_t<stopped()>{}, e) ==
           sb);
    expect(!ex::sync_wait(std::move(pass)));
  };
  "B8 projected conflicts survive forwarding until an explicit hop"_test = [] {
    worker a, b, parent;
    auto conflict = [&] {
      return ex::just(7) |
             ex::if_then_else([](int) { return true; },
                              ex::continues_on(a.loop.get_scheduler()),
                              ex::continues_on(b.loop.get_scheduler())) |
             ex::then([](int n) noexcept { return n; }) | ex::select<0> |
             ex::write_env(ex::prop{marker{}, 73});
    };
    auto s = conflict();
    static_assert(!reads_start<decltype(s)>);
    auto next = ex::let_value(std::move(s),
                              [](int &) { return ex::read_env(probe{}); });
    const parent_env e{ex::get_start_scheduler, parent.loop.get_scheduler()};
    auto r = ex::sync_wait(ex::write_env(std::move(next), e));
    expect(r && !std::get<0>(*r).start &&
           std::get<0>(*r).thread == a.driver.get_id());
    auto merged = conflict() | ex::continues_on(parent.loop.get_scheduler());
    expect(common(ex::get_env(merged), e) == parent.loop.get_scheduler());
    check(std::move(merged), parent, true);
    auto identity = ex::then([](int n) noexcept { return n; });
    auto synchronous = ex::just(7) | ex::if_then_else([](int) { return true; },
                                                      identity, identity);
    static_assert(reads_start<decltype(synchronous)>);
  };
  "B9 same-type delegation cannot lend the stored handle"_test = [] {
    worker a, b, parent;
    delegate d{a.loop.get_scheduler(), b.loop.get_scheduler()};
    const parent_env e{ex::get_start_scheduler, parent.loop.get_scheduler()};
    expect(common(ex::get_env(ex::continues_on(ex::just(1), d)), e).stored ==
           d.target);
    auto s = ex::just(1) |
             ex::if_then_else([](int) { return true; }, ex::continues_on(d),
                              ex::then([](int) { return 1L; }));
    static_assert(!exact<decltype(s), int>);
    auto next = ex::let_value(std::move(s),
                              [](auto &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait(ex::write_env(std::move(next), e));
    expect(r && !std::get<0>(*r).start &&
           std::get<0>(*r).thread == b.driver.get_id());
  };
  "B10 nested same-type retarget invalidates a bound destination"_test = [] {
    worker a, b;
    auto e = ex::env{ex::prop{ex::get_domain, redirect{}},
                     ex::prop{destination{}, b.loop.get_scheduler()}};
    auto s =
        ex::just(7) | ex::if_then_else([](int) { return true; },
                                       ex::continues_on(a.loop.get_scheduler()),
                                       ex::then([](int) { return 1L; }));
    masked(s, e);
    auto next = ex::let_value(std::move(s),
                              [](auto &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait(ex::write_env(std::move(next), e));
    expect(r && !std::get<0>(*r).start &&
           std::get<0>(*r).thread == b.driver.get_id());
  };
  "B11 branch and setup exceptions can collide"_test = [] {
    worker a, b;
    auto s = ex::continues_on(ex::just(7), a.loop.get_scheduler()) |
             ex::if_then_else([](int) { return true; },
                              [target = b.loop.get_scheduler()](auto) {
                                return ex::continues_on(
                                    ex::just_error(std::make_exception_ptr(42)),
                                    target);
                              },
                              ex::then([](int) {}));
    static_assert(!has_route<decltype(s), failure>);
    auto r =
        ex::sync_wait(ex::upon_error(std::move(s), [&](std::exception_ptr) {
          expect(std::this_thread::get_id() == b.driver.get_id());
        }));
    expect(bool(r));
  };

  "B12 only fallible inputs contribute setup error routes"_test = [] {
    worker a, b;
    const auto sa = a.loop.get_scheduler(), sb = b.loop.get_scheduler();
    const parent_env e{ex::get_start_scheduler, sa};
    int predicates = 0, factories = 0;
    auto arm = [&](auto &&seed) noexcept {
      ++factories;
      return std::move(seed);
    };
    auto choose = [&]<class T>(const T &) noexcept(std::same_as<T, int>) {
      ++predicates;
      if constexpr (std::same_as<T, long>)
        throw 42;
      return true;
    };
    auto s =
        recover(branch{{sa, sb}, true}) | ex::if_then_else(choose, arm, arm);
    auto attrs = ex::get_env(s);
    static_assert(shared<decltype(s), value(long), failure>);
    static_assert(!shared<decltype(s), value(int), failure>);
    expect(attrs.query(ex::signature_scheduler_t<failure>{}, e) == sb);
    expect(!predicates && !factories);
    auto observed = ex::let_error(std::move(s), [](std::exception_ptr &) {
      return ex::read_env(probe{});
    });
    auto result =
        ex::sync_wait_with_variant(ex::write_env(std::move(observed), e));
    expect(result && std::holds_alternative<std::tuple<observation>>(*result));
    if (result && std::holds_alternative<std::tuple<observation>>(*result)) {
      auto &o = std::get<0>(std::get<std::tuple<observation>>(*result));
      expect(o.start && *o.start == sb && o.thread == b.driver.get_id());
    }
    expect(predicates == 1 && !factories);
    auto safe = branch{{sa, sb}, false} |
                ex::if_then_else([](int) noexcept { return false; }, arm, arm);
    static_assert(!has_route<decltype(safe), failure>);
    expect(common(ex::get_env(safe), e) == sa && !factories);
  };
}
