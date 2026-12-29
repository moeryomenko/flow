#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
template <class S> void delivery(S s, worker &target) {
  const auto env = ex::prop{ex::get_stop_token, ex::never_stop_token{}};
  constexpr auto get = ex::get_completion_scheduler<ex::set_value_t>;
  if constexpr (requires { get(ex::get_env(s), env); })
    expect(get(ex::get_env(s), env) == target.loop.get_scheduler());
  else
    expect(false);
  expect(reads_start<S>);
  check(std::move(s), target, true);
}

template <class S> void split(S s, worker &target) {
  const auto env = ex::prop{ex::get_stop_token, ex::never_stop_token{}};
  constexpr auto get = ex::get_completion_scheduler<ex::set_value_t>;
  expect(!requires { get(ex::get_env(s), env); });
  expect(reads_start<S>);
  check(std::move(s), target, true);
}
} // namespace

int main() {
  "inner launch supplies the value site at two and three levels"_test = [] {
    worker first, second, third;
    auto a = first.loop.get_scheduler();
    auto b = second.loop.get_scheduler();
    auto c = third.loop.get_scheduler();
    auto inner = ex::starts_on(b, ex::just(7));
    delivery(ex::starts_on(a, inner), second);
    delivery(ex::starts_on(a, ex::starts_on(b, ex::starts_on(c, ex::just(7)))),
             third);
    auto moved = ex::starts_on(b, ex::continues_on(ex::just(7), c));
    delivery(ex::starts_on(a, moved), third);
  };

  "inner signatures survive without claiming one common channel"_test = [] {
    both([](branch s, worker &target, worker &other) {
      auto a = other.loop.get_scheduler();
      auto b = target.loop.get_scheduler();
      auto nested = ex::starts_on(a, ex::starts_on(b, recover(s)));
      split(nested, target);
      check(ex::into_variant(nested), target, false);
    });
  };

  "a factory with an unknown destination remains lazy"_test = [] {
    worker first, second;
    auto a = first.loop.get_scheduler();
    auto b = second.loop.get_scheduler();
    int calls = 0;
    auto dynamic = ex::let_value(ex::just(), [&] {
      ++calls;
      return ex::continues_on(ex::just(7), b);
    });
    auto work = ex::starts_on(a, ex::starts_on(b, std::move(dynamic)));
    expect(!reads_start<decltype(work)>);
    expect(calls == 0);
    check(std::move(work), second, false);
    expect(calls == 1);
  };
}
