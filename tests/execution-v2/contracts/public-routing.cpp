#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
template <class Tag, class S, class E>
constexpr bool available = requires(const S &s, const E &e) {
  ex::get_completion_scheduler<Tag>(ex::get_env(s), e);
};

template <class Tag = ex::set_value_t, class S, class E>
void exact(const S &s, const E &e, scheduler expected) {
  static_assert(ex::sender_in<S, E>);
  if constexpr (available<Tag, S, E>) {
    constexpr auto get = ex::get_completion_scheduler<Tag>;
    static_assert(noexcept(get(ex::get_env(s), e)));
    static_assert(std::same_as<decltype(get(ex::get_env(s), e)), scheduler>);
    expect(get(ex::get_env(s), e) == expected);
  } else {
    expect(false);
  }
}

template <class Tag, class S, class E> void absent(const S &, const E &) {
  static_assert(ex::sender_in<S, E>);
  expect(!available<Tag, S, E>);
}

struct relay {
  using scheduler_concept = ex::scheduler_tag;
  scheduler nested;
  int *reads;
  bool operator==(const relay &) const = default;
  auto schedule() const noexcept { return ex::schedule(nested); }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::get_forward_progress_guarantee(nested);
  }
  const scheduler &
  query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    ++*reads;
    return nested;
  }
};

struct rewrite : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::let_value_t>
  static auto transform_sender(ex::start_t, S &&, const E &) {
    return ex::just(42);
  }
};

const auto env = ex::prop{ex::get_stop_token, ex::never_stop_token{}};
} // namespace

int main() {
  "value, error and stopped require a nonempty proven channel"_test = [] {
    ex::run_loop loop;
    auto q = loop.get_scheduler();
    auto value = ex::starts_on(q, ex::just(7));
    exact(value, env, q);
    absent<ex::set_stopped_t>(value, env);
    auto error = ex::starts_on(q, ex::just_error(7));
    exact<ex::set_error_t>(error, env, q);
    absent<ex::set_value_t>(error, env);
    auto stop = ex::starts_on(q, ex::just_stopped());
    exact<ex::set_stopped_t>(stop, env, q);
    absent<ex::set_value_t>(stop, env);
  };

  "value packing preserves one common channel in both orders"_test = [] {
    ex::run_loop first, last;
    auto a = first.get_scheduler();
    auto b = last.get_scheduler();
    auto values = recover(branch{{a, b}, false});
    auto child = ex::continues_on(values, b);
    auto launched = ex::starts_on(a, child);
    exact(child, env, b);
    exact(ex::into_variant(child), env, b);
    exact(launched, env, b);
    exact(ex::into_variant(launched), env, b);
    exact(ex::starts_on(a, ex::into_variant(child)), env, b);
    auto split = ex::starts_on(a, values);
    absent<ex::set_value_t>(split, env);
    absent<ex::set_value_t>(ex::into_variant(split), env);
  };

  "optional includes the first hop only when it can stop"_test = [] {
    ex::run_loop first, last;
    auto a = first.get_scheduler();
    auto b = last.get_scheduler();
    auto child = ex::continues_on(source<true>{{a, b}, true}, b);
    auto work = ex::stopped_as_optional(ex::starts_on(a, child));
    exact(work, env, b);
    exact(ex::starts_on(a, ex::stopped_as_optional(child)), env, b);
    absent<ex::set_stopped_t>(work, env);
    ex::inplace_stop_source source;
    auto cancellable = ex::prop{ex::get_stop_token, source.get_token()};
    absent<ex::set_value_t>(work, cancellable);
    source.request_stop();
    absent<ex::set_value_t>(work, cancellable);
  };

  "a channel reads its delegate once and owns the snapshot"_test = [] {
    ex::run_loop first, last;
    auto a = first.get_scheduler();
    auto b = last.get_scheduler();
    int reads = 0;
    auto values = recover(branch{{a, b}, false});
    auto work = ex::starts_on(a, ex::continues_on(values, relay{b, &reads}));
    expect(reads == 0);
    exact(work, env, b);
    expect(reads == 1);
  };

  "a domain rewriting the lowered launch blocks publication"_test = [] {
    ex::run_loop loop;
    auto work = ex::starts_on(loop.get_scheduler(), ex::just(7));
    absent<ex::set_value_t>(work, ex::prop{ex::get_domain, rewrite{}});
  };
}
