#include "route-fixture.hpp"

using namespace routing;
using namespace boost::ut;

namespace {
using value = ex::set_value_t;
constexpr auto get = ex::get_completion_scheduler<value>;
const auto env = ex::prop{ex::get_stop_token, ex::never_stop_token{}};

struct passive : ex::default_domain {};

struct redirect : ex::default_domain {
  struct next {
    using sender_concept = ex::sender_tag;
    auto get_env() const noexcept {
      return ex::prop{ex::get_completion_domain<>, redirect{}};
    }
  };

  template <class E> static auto transform_sender(value, next, const E &e) {
    return ex::continues_on(ex::just(std::optional<int>{71}),
                            e.query(marker{}));
  }
};

struct delivered : ex::default_domain {
  // A delivery domain must not become the domain of the outer launch.
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::starts_on_t>
  static auto transform_sender(value, S &&, const E &) {
    return ex::just(99);
  }

  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::stopped_as_optional_t> &&
             requires(const E &e) { e.query(marker{}); }
  static auto transform_sender(value, S &&, const E &) {
    return redirect::next{};
  }
};

struct tagged {
  using scheduler_concept = ex::scheduler_tag;
  scheduler nested;
  bool operator==(const tagged &) const = default;
  auto schedule() const noexcept { return ex::schedule(nested); }
  auto query(ex::get_forward_progress_guarantee_t) const noexcept {
    return ex::get_forward_progress_guarantee(nested);
  }
  delivered query(ex::get_completion_domain_t<value>) const noexcept {
    return {};
  }
};

struct nested_rewrite : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::let_value_t> &&
             requires(const E &e) { ex::get_start_scheduler(e); }
  static auto transform_sender(ex::start_t, S &&, const E &) {
    return ex::just(43);
  }
};

struct nested_move : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::let_value_t> &&
             requires(const E &e) {
               ex::get_start_scheduler(e);
               e.query(marker{});
             }
  static auto transform_sender(ex::start_t, S &&, const E &e) {
    return ex::continues_on(ex::just(47), e.query(marker{}));
  }
};

struct retarget : ex::default_domain {
  using transfer =
      decltype(ex::continues_on(ex::just(7), std::declval<scheduler>()));

  template <class E>
  static auto transform_sender(ex::start_t, transfer, const E &e) {
    return ex::continues_on(ex::just(7), e.query(marker{}));
  }
};

struct pack_rewrite : ex::default_domain {
  template <class S, class E>
    requires std::same_as<ex::tag_of_t<S>, ex::stopped_as_optional_t>
  static auto transform_sender(ex::start_t, S &&, const E &) {
    return ex::just(std::optional<int>{51});
  }
};

struct child_rewrite : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, source<true> s, const E &) {
    return ex::just(s.second ? 61 : 62);
  }
};

template <class S, class E> void hidden(const S &s, const E &e) {
  static_assert(ex::sender_in<S, E>);
  expect(!requires { get(ex::get_env(s), e); });
}

template <class S, class E, class Q> void known(const S &s, const E &e, Q q) {
  static_assert(ex::sender_in<S, E>);
  if constexpr (requires { get(ex::get_env(s), e); }) {
    static_assert(noexcept(get(ex::get_env(s), e)));
    expect(get(ex::get_env(s), e) == q);
  } else {
    expect(false);
  }
}
} // namespace

int main() {
  "tagged delivery and untagged launch dispatch stay independent"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    tagged b{delivery.loop.get_scheduler()};
    auto s = ex::starts_on(a, ex::continues_on(ex::just(7), b));
    using attrs = decltype(ex::get_env(s));
    static_assert(std::same_as<decltype(ex::get_completion_domain<>(
                                   std::declval<attrs>(), env)),
                               ex::default_domain>);
    static_assert(std::same_as<decltype(ex::get_completion_domain<value>(
                                   std::declval<attrs>(), env)),
                               delivered>);
    known(s, env, b);
    auto result = ex::sync_wait(ex::then(std::move(s), [](int n) {
      return std::pair{n, std::this_thread::get_id()};
    }));
    expect(result && std::get<0>(*result).first == 7 &&
           std::get<0>(*result).second == delivery.driver.get_id());
  };

  "a value domain can rewrite packing through another domain"_test = [] {
    worker original, delivery;
    tagged b{original.loop.get_scheduler()};
    auto e = ex::env{ex::prop{marker{}, delivery.loop.get_scheduler()}, env};
    auto s = ex::stopped_as_optional(ex::continues_on(ex::just(7), b));
    known(s, env, b);
    hidden(s, e);
    using sig = value(std::optional<int>);
    auto exact = []<class Attr, class E>(const Attr &attrs, const E &env) {
      expect(!requires { attrs.query(ex::signature_scheduler_t<sig>{}, env); });
    };
    exact(ex::get_env(s), e);
    auto observed = ex::then(std::move(s), [](std::optional<int> n) {
      return std::pair{n, std::this_thread::get_id()};
    });
    auto r = ex::sync_wait(ex::write_env(std::move(observed), e));
    expect(r && std::get<0>(*r).first == 71 &&
           std::get<0>(*r).second == delivery.driver.get_id());
  };

  "changing only the resource invalidates the original proof"_test = [] {
    worker original, delivery;
    auto e = ex::env{ex::prop{ex::get_domain, retarget{}},
                     ex::prop{marker{}, delivery.loop.get_scheduler()}, env};
    auto child = ex::continues_on(ex::just(7), original.loop.get_scheduler());
    auto mapped = ex::then(child, [](int n) noexcept { return n; });
    hidden(ex::into_variant(mapped), e);
    hidden(ex::starts_on(original.loop.get_scheduler(), mapped), e);
    auto s = ex::into_variant(child);
    hidden(s, e);
    auto observed =
        ex::then(std::move(s), [](auto) { return std::this_thread::get_id(); });
    auto r = ex::sync_wait(ex::write_env(std::move(observed), e));
    expect(r && std::get<0>(*r) == delivery.driver.get_id());
  };

  "an unrelated domain preserves the inner scheduler"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    auto s = ex::starts_on(a, ex::starts_on(b, ex::just(7)));
    auto e = ex::prop{ex::get_domain, passive{}};
    known(s, e, b);
    check(ex::write_env(std::move(s), e), delivery, true);
  };

  "only the inner lowered sender is rewritten in the projected env"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    auto e = ex::prop{ex::get_domain, nested_rewrite{}};
    auto s = ex::starts_on(a, ex::starts_on(b, ex::just(7)));
    known(s, env, b);
    known(s, e, a);
    auto r = ex::sync_wait(ex::write_env(std::move(s), e));
    expect(r && std::get<0>(*r) == 43);
  };

  "an opaque migration inside a launch hides the original site"_test = [] {
    worker launch, inner, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = inner.loop.get_scheduler();
    auto c = delivery.loop.get_scheduler();
    auto e =
        ex::env{ex::prop{ex::get_domain, nested_move{}}, ex::prop{marker{}, c}};
    auto s = ex::starts_on(a, ex::starts_on(b, ex::just(7)));
    hidden(s, e);
    auto observed = ex::then(std::move(s), [](int n) {
      return std::pair{n, std::this_thread::get_id()};
    });
    auto r = ex::sync_wait(ex::write_env(std::move(observed), e));
    expect(r && std::get<0>(*r).first == 47 &&
           std::get<0>(*r).second == delivery.driver.get_id());
  };

  "packing cannot reuse a proof after a start domain rewrite"_test = [] {
    worker delivery;
    auto b = delivery.loop.get_scheduler();
    auto child = ex::continues_on(source<true>{{b, b}, false}, b);
    auto s = ex::stopped_as_optional(child);
    auto e = ex::env{ex::prop{ex::get_domain, pack_rewrite{}}, env};
    known(s, env, b);
    hidden(s, e);
    // Ordinary forwarding also has to respect this rewrite.
    auto direct = ex::stopped_as_optional(ex::continues_on(ex::just(7), b));
    known(direct, env, b);
    hidden(direct, e);
    auto r = ex::sync_wait(ex::write_env(std::move(s), e));
    expect(r && std::get<0>(*r) == 51);
  };

  "an inline replacement does not inherit the original child site"_test = [] {
    worker launch, delivery;
    auto a = launch.loop.get_scheduler();
    auto b = delivery.loop.get_scheduler();
    auto e = ex::prop{ex::get_domain, child_rewrite{}};
    auto original = source<true>{{b, b}, true};
    hidden(ex::into_variant(original), e);
    auto s = ex::starts_on(a, original);
    known(s, env, b);
    known(s, e, a);
    auto r = ex::sync_wait(ex::write_env(std::move(s), e));
    expect(r && std::get<0>(*r) == 61);
  };
}
