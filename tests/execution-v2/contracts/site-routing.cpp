#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
struct rewrite : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::let_stopped_t>
  static auto transform_sender(ex::start_t, S &&, const E &e) {
    return ex::continues_on(ex::just_error(7), ex::get_scheduler(e));
  }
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

  "a domain can move the lowered stop conversion"_test = [] {
    using E =
        decltype(ex::env{ex::prop{ex::get_domain, rewrite{}},
                         ex::prop{ex::get_scheduler, std::declval<scheduler>()},
                         std::declval<parent_env>(),
                         ex::prop{ex::get_stop_token, ex::never_stop_token{}}});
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
}
