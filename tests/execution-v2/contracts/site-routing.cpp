#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
template <class S> void unknown_join(S s) {
  expect(!reads_start<S>);
  auto work = ex::let_value(std::move(s),
                            [](auto &...) { return ex::read_env(probe{}); });
  auto r =
      ex::sync_wait(ex::write_env(std::move(work), ex::prop{marker{}, 73}));
  expect(r && !std::get<0>(*r).start && std::get<0>(*r).has_scheduler &&
         std::get<0>(*r).property == 73);
}

struct delegate {
  using scheduler_concept = ex::scheduler_tag;
  scheduler nested;
  bool operator==(const delegate &) const = default;
  auto schedule() const noexcept { return ex::schedule(nested); }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::get_forward_progress_guarantee(nested);
  }
  const scheduler &
  query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return nested;
  }
};

struct rewrite : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, decltype(ex::just(7)) &,
                               const E &e) {
    return ex::continues_on(ex::just(7), ex::get_scheduler(e));
  }

  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::let_stopped_t>
  static auto transform_sender(ex::start_t, S &&, const E &e) {
    return ex::continues_on(ex::just_error(7), ex::get_scheduler(e));
  }
};

struct join_domain : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::when_all_t>
  static auto transform_sender(ex::set_value_t, S &&, const E &) {
    return ex::just(42);
  }
};

struct domain_child {
  using sender_concept = ex::sender_tag;
  auto get_env() const noexcept { return *this; }
  join_domain query(ex::get_completion_domain_t<>) const noexcept { return {}; }
};

struct token {};
struct migrate : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, decltype(ex::just(token{})),
                               const E &e) {
    return ex::continues_on(ex::just(7), ex::get_scheduler(e));
  }
};
} // namespace

int main() {
  "starts_on distinguishes start and completion"_test = [] {
    worker a, b;
    auto q = a.loop.get_scheduler();
    check(ex::starts_on(q, ex::just(7)), a, true);
    check(ex::starts_on(delegate{q}, ex::just(7)), a, true);
    check(
        ex::starts_on(q, ex::continues_on(ex::just(7), b.loop.get_scheduler())),
        b, true);
    check(ex::starts_on(q, ex::then(ex::just(7), [](int v) { return v; })), a,
          true);
  };

  "starts_on preserves a split or a collision in its child"_test = [] {
    both([](branch s, worker &target, worker &other) {
      auto q = other.loop.get_scheduler();
      check(ex::starts_on(q, recover(s)), target, true);
      check(ex::starts_on(q, collision(s)), target, false);
    });
  };

  "inline composition keeps the exact input after replacement"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto l = ex::let_value(recover(s), [](auto &v) {
        auto m = ex::then(ex::just(v), [](auto x) noexcept { return x; });
        return ex::write_env(ex::then(std::move(m), [](auto x) { return x; }),
                             ex::prop{marker{}, 3});
      });
      check(std::move(l), target, true);
    });
  };

  "inline error and stopped recovery keep their input"_test = [] {
    worker a, b;
    places sites{a.loop.get_scheduler(), b.loop.get_scheduler()};
    auto l = ex::let_error(branch{sites, true}, [](long &e) {
      return ex::upon_error(ex::just_error(e), [](long x) { return x; });
    });
    check(std::move(l), b, true);
    auto t = ex::let_stopped(source<true>{sites, true}, [] {
      return ex::upon_stopped(ex::just_stopped(), [] { return 7L; });
    });
    check(std::move(t), b, true);
  };

  "an explicit start overrides a fan-in conflict inside the handler"_test = [] {
    worker a, b;
    auto joint = ex::when_all(ex::schedule(a.loop.get_scheduler()));
    int calls = 0;
    auto observed = ex::let_value(std::move(joint), [&] {
      ++calls;
      return ex::write_env(
          ex::read_env(ex::get_start_scheduler),
          ex::prop{ex::get_start_scheduler, b.loop.get_scheduler()});
    });
    expect(calls == 0);
    auto result = ex::sync_wait(std::move(observed));
    expect(result && std::get<0>(*result) == b.loop.get_scheduler() &&
           calls == 1);
  };

  "a domain can move an lvalue child or the lowered stop conversion"_test = [] {
    using E =
        decltype(ex::env{ex::prop{ex::get_domain, rewrite{}},
                         ex::prop{ex::get_scheduler, std::declval<scheduler>()},
                         std::declval<parent_env>(),
                         ex::prop{ex::get_stop_token, ex::never_stop_token{}}});
    using Fan = decltype(ex::when_all(ex::just(7)));
    using Observed =
        decltype(ex::let_value(std::declval<Fan>(), inspect_start{}));
    static_assert(ex::sender_in<Fan &, E>);
    expect(!ex::sender_in<Observed &, E>);
    expect(!ex::sender_in<Observed, E>);

    using Converted = decltype(ex::stopped_as_error(ex::just_stopped(), 7));
    using Handled =
        decltype(ex::let_error(std::declval<Converted>(), inspect_start{}));
    static_assert(ex::sender_in<Converted, E>);
    expect(!ex::sender_in<Handled, E>);
  };

  "a nested transform can invalidate the inline proof"_test = [] {
    using E =
        decltype(ex::env{ex::prop{ex::get_domain, migrate{}},
                         ex::prop{ex::get_scheduler, std::declval<scheduler>()},
                         std::declval<parent_env>()});
    auto l = ex::let_value(ex::just(), [] {
      return ex::then(ex::just(token{}), [](auto) { return 7; });
    });
    static_assert(ex::sender_in<decltype(l), E>);
    using observed = decltype(ex::let_value(l, inspect_start{}));
    expect(!ex::sender_in<observed, E>);
  };

  "a unary join preserves the child completion domain"_test = [] {
    auto joined = ex::when_all(domain_child{});
    auto result = ex::sync_wait(std::move(joined));
    expect(result && std::get<0>(*result) == 42);
  };

  "fan in includes startup even with one async child"_test = [] {
    worker a, b;
    auto x = ex::continues_on(ex::just(7), a.loop.get_scheduler());
    auto y = ex::continues_on(ex::just(8), b.loop.get_scheduler());
    unknown_join(ex::when_all(x));
    unknown_join(ex::when_all(ex::just(), x));
    unknown_join(ex::when_all(x, y));
    unknown_join(ex::when_all_with_variant(x, y));
    check(ex::continues_on(ex::when_all(x, y), b.loop.get_scheduler()), b,
          true);
  };

  "inline fan in inherits with an unstoppable parent"_test = [] {
    worker w;
    auto q = w.loop.get_scheduler();
    auto j = ex::when_all(ex::just(7), ex::just(8));
    auto work =
        ex::let_value(j, [](int &, int &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait(ex::write_env(
        std::move(work),
        ex::env{ex::prop{ex::get_start_scheduler, q},
                ex::prop{ex::get_stop_token, ex::never_stop_token{}}}));
    expect(r && std::get<0>(*r).start == q);
    using E = decltype(ex::env{
        std::declval<parent_env>(),
        ex::prop{ex::get_stop_token, std::declval<ex::inplace_stop_token>()}});
    using observed = decltype(ex::let_value(j, inspect_start{}));
    expect(!ex::sender_in<observed, E>);
  };
}
