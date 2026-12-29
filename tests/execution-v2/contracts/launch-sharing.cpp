#include "route-fixture.hpp"

#include <stdexcept>

using namespace routing;
using namespace boost::ut;

namespace {
template <class S> void packed(S s, worker &target, bool exact) {
  expect(reads_start<S> == exact);
  check(std::move(s), target, exact);
}

template <bool Temporary> struct counted {
  using scheduler_concept = ex::scheduler_tag;
  scheduler nested;
  int *reads;
  bool operator==(const counted &) const = default;
  auto schedule() const noexcept { return ex::schedule(nested); }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::get_forward_progress_guarantee(nested);
  }
  decltype(auto)
  query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    if constexpr (Temporary) {
      // The final delegate returns a reference into this temporary.
      return counted<false>{nested, reads};
    } else {
      ++*reads;
      return (nested);
    }
  }
};

template <class Attr>
void verify_read(const Attr &attrs, scheduler target, int &reads) {
  using Group =
      ex::detail::shared_route<ex::set_value_t(int), ex::set_value_t(long)>;
  const auto env =
      ex::env{ex::prop{ex::get_stop_token, ex::never_stop_token{}}};
  static_assert(
      !requires { attrs.shared_scheduler(ex::detail::shared_route<>{}, env); });
  if constexpr (requires { attrs.shared_scheduler(Group{}, env); }) {
    static_assert(noexcept(attrs.shared_scheduler(Group{}, env)));
    static_assert(std::same_as<decltype(attrs.shared_scheduler(Group{}, env)),
                               scheduler>);
    expect(reads == 0);
    auto result = attrs.shared_scheduler(Group{}, env);
    expect(result == target);
    expect(reads == 1);
  } else {
    expect(false);
  }
}

using stoppable_env = decltype(ex::env{
    std::declval<parent_env>(),
    ex::prop{ex::get_stop_token, std::declval<ex::inplace_stop_token>()}});
} // namespace

int main() {
  "two values read one owned delivery scheduler"_test = [] {
    ex::run_loop a, b;
    int reads = 0;
    auto q = b.get_scheduler();
    auto input = recover(branch{{a.get_scheduler(), q}, false});
    auto child = ex::continues_on(std::move(input), counted<true>{q, &reads});
    verify_read(ex::get_env(child), q, reads);
    reads = 0;
    auto work = ex::starts_on(a.get_scheduler(), std::move(child));
    verify_read(ex::get_env(work), q, reads);
  };

  "inline alternatives use the launch scheduler"_test = [] {
    worker launch;
    for (bool fail : {false, true}) {
      auto input = ex::then(ex::just(), [fail] {
        if (fail)
          throw std::runtime_error("inline");
        return 7;
      });
      auto child = ex::upon_error(
          std::move(input),
          [](const std::exception_ptr &) noexcept { return 42L; });
      packed(ex::into_variant(
                 ex::starts_on(launch.loop.get_scheduler(), std::move(child))),
             launch, true);
    }
  };

  "variant after launch uses the common delivery scheduler"_test = [] {
    both([](branch s, worker &target, worker &other) {
      auto a = other.loop.get_scheduler();
      auto b = target.loop.get_scheduler();
      auto child = ex::continues_on(recover(s), b);
      packed(ex::into_variant(ex::starts_on(a, child)), target, true);
      packed(ex::starts_on(a, ex::into_variant(child)), target, true);
    });
  };

  "optional after launch uses the common value and stop site"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    for (bool stop : {false, true}) {
      auto child = ex::continues_on(source<true>{{a, b}, stop}, b);
      auto work = ex::stopped_as_optional(ex::starts_on(a, child));
      packed(std::move(work), delivery, true);
      packed(ex::starts_on(a, ex::stopped_as_optional(child)), delivery, true);
    }
  };

  "distinct instances of one scheduler type do not prove sharing"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    for (bool second : {false, true}) {
      auto &target = second ? delivery : launch;
      auto values = recover(branch{{a, b}, second});
      packed(ex::into_variant(ex::starts_on(a, values)), target, false);
      source<true> st{{a, b}, second};
      packed(ex::stopped_as_optional(ex::starts_on(a, st)), target, false);
    }
  };

  "a dynamic factory cannot prove a common route during discovery"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    int calls = 0;
    auto dynamic = ex::let_value(ex::just(), [&] {
      ++calls;
      return ex::continues_on(recover(branch{{a, b}, true}), b);
    });
    auto work = ex::into_variant(ex::starts_on(a, std::move(dynamic)));
    expect(!reads_start<decltype(work)>);
    auto observed = ex::let_value(std::move(work), [a](auto &) {
      return ex::write_env(ex::read_env(ex::get_start_scheduler),
                           ex::prop{ex::get_start_scheduler, a});
    });
    static_assert(ex::sender_in<decltype(observed), parent_env>);
    expect(calls == 0);
    auto result = ex::sync_wait(std::move(observed));
    expect(result && std::get<0>(*result) == a);
    expect(calls == 1);
  };

  "launch stop and child stop block optional inheritance"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    for (bool cancel : {false, true}) {
      for (bool stop : {false, true}) {
        ex::inplace_stop_source source;
        if (cancel)
          source.request_stop();
        auto child = ex::continues_on(routing::source<true>{{a, b}, stop}, b);
        auto work = ex::stopped_as_optional(ex::starts_on(a, child));
        using Read = decltype(ex::let_value(work, inspect_start{}));
        expect(!ex::sender_in<Read, stoppable_env>);
        auto observed = ex::let_value(
            std::move(work), [](auto &) { return ex::read_env(probe{}); });
        auto r = ex::sync_wait(
            ex::write_env(std::move(observed),
                          ex::prop{ex::get_stop_token, source.get_token()}));
        expect(bool(r));
        if (r) {
          auto &o = std::get<0>(*r);
          expect(!o.start && o.has_scheduler);
          expect(o.thread == (cancel ? launch : delivery).driver.get_id());
        }
      }
    }
  };
}
