#include "route-fixture.hpp"

#include <atomic>
#include <semaphore>
#include <utility>

struct certified_final final : flow::execution::default_domain {};

template <>
inline constexpr bool flow::execution::enable_passive_domain<certified_final> =
    true;

namespace {
using namespace routing;
using namespace boost::ut;
using value = ex::set_value_t;
using transfer =
    decltype(ex::continues_on(ex::just(7), std::declval<scheduler>()));
constexpr auto get = ex::get_completion_scheduler<value>;
struct destination : ex::forwarding_query_t {};
struct redirect : ex::default_domain {
  inline static std::atomic<int> calls;
  template <class E>
  static auto transform_sender(ex::start_t, transfer, const E &env) {
    ++calls;
    return ex::continues_on(ex::just(7), env.query(destination{}));
  }
};

template <class S, class E> void hidden(const S &s, const E &e) {
  auto attrs = ex::get_env(s);
  expect(!requires { get(attrs, e); });
  expect(
      !requires { attrs.query(ex::signature_scheduler_t<value(int)>{}, e); });
  expect(!requires {
    attrs.shared_scheduler(ex::detail::shared_route<value(int)>{}, e);
  });
}

// Even an owner-certified passive domain delegates to a sender tag.
struct changing_tag {
  template <class S, class E>
  static auto transform_sender(ex::start_t, S s, const E &e) {
    s.target = e.query(destination{});
    return s;
  }
};
struct tagged {
  using sender_concept = ex::sender_tag;
  changing_tag tag;
  scheduler target;
};
using tagged_env = ex::env<ex::prop<ex::get_domain_t, certified_final>,
                           ex::prop<destination, scheduler>>;
static_assert(!ex::detail::route_transform<tagged &&, tagged_env, tagged>);

struct channel_redirect : ex::default_domain {
  template <class E>
  static auto transform_sender(
      ex::start_t,
      decltype(ex::continues_on(ex::just_error(9), std::declval<scheduler>())),
      const E &env) {
    return ex::continues_on(ex::just_error(9), env.query(destination{}));
  }
  template <class E>
  static auto transform_sender(
      ex::start_t,
      decltype(ex::continues_on(ex::just_stopped(), std::declval<scheduler>())),
      const E &env) {
    return ex::continues_on(ex::just_stopped(), env.query(destination{}));
  }
};
struct owned_redirect : ex::default_domain {
  template <class E>
    requires(sizeof(E) > sizeof(void *))
  static auto transform_sender(ex::start_t, transfer, const E &env) {
    return ex::continues_on(ex::just(7), env.query(destination{}));
  }
};

struct borrowed_redirect : ex::default_domain {
  template <class E>
    requires(sizeof(E) == sizeof(void *) && std::copy_constructible<E>)
  static auto transform_sender(ex::start_t, transfer, const E &env) {
    return ex::continues_on(ex::just(7), env.query(destination{}));
  }
};

struct inspect_replacement : ex::default_domain {
  template <class E>
  static auto transform_sender(ex::start_t, transfer, const E &e) {
    // Use a distinct payload so the replacement cannot trigger itself.
    auto target = e.query(destination{});
    return ex::let_value(
        ex::continues_on(ex::just(7L), target), [target](long &) {
          return ex::then(ex::read_env(ex::get_start_scheduler),
                          [target](scheduler start) noexcept {
                            return start == target ? 7 : -1;
                          });
        });
  }
};
struct intermediate : ex::default_domain {
  struct step {
    using sender_concept = ex::sender_tag;
  };
  template <class E>
  static step transform_sender(ex::start_t, transfer, const E &) {
    return {};
  }
  template <class E>
  static auto transform_sender(ex::start_t, step, const E &e) {
    return ex::continues_on(ex::just(7), e.query(destination{}));
  }
};

struct replace_outer : ex::default_domain {
  template <class S, class E>
    requires(std::same_as<ex::tag_of_t<S>, ex::then_t> ||
             std::same_as<ex::tag_of_t<S>, ex::bulk_chunked_t> ||
             std::same_as<ex::tag_of_t<S>, ex::detail::write_env_adaptor>)
  static auto transform_sender(ex::start_t, S &&, const E &env) {
    return ex::continues_on(ex::just(7), env.query(destination{}));
  }
};

struct passive_final final : ex::default_domain {};
struct passive : ex::default_domain {};
struct active_final final : ex::default_domain {
  using default_domain::transform_sender;
  template <class E>
    requires requires(const E &e) { e.query(destination{}); }
  static auto transform_sender(ex::start_t, transfer &&, const E &e) {
    return ex::continues_on(ex::just(7), e.query(destination{}));
  }
};
struct exact_final final : ex::default_domain {
  using default_domain::transform_sender;
  using environment = ex::prop<ex::get_domain_t, exact_final>;
  static transfer transform_sender(ex::start_t, const transfer &input,
                                   const environment &) {
    return input;
  }
};
struct hidden_final final : ex::default_domain {
private:
  static void transform_sender() = delete;
};
struct value_domain final : ex::default_domain {
  template <class E>
  static auto transform_sender(value, transfer s, const E &) noexcept {
    return s;
  }
};
static_assert(
    !ex::detail::standard_steps<
        ex::detail::transformation<value, value_domain, transfer &&, ex::env<>>,
        ex::env<>>());

struct trace {
  std::binary_semaphore done{0};
  std::thread::id callback, delivery;
  std::optional<scheduler> start;
  int result{};
};
template <class Env> struct receiver {
  using receiver_concept = ex::receiver_tag;
  Env environment;
  trace *record;
  const Env &get_env() const noexcept { return environment; }
  void set_value(observation obs) && noexcept {
    record->callback = obs.thread;
    record->start = obs.start;
    std::move(*this).set_value(obs.has_scheduler ? obs.property : 0);
  }
  void set_value(int n) && noexcept {
    record->delivery = std::this_thread::get_id();
    record->result = n;
    record->done.release();
  }
  template <class Error> void set_error(Error &&) && noexcept {
    record->done.release();
  }
  void set_stopped() && noexcept { record->done.release(); }
};

template <class Domain> void nested(worker &a, worker &b) {
  auto target = b.loop.get_scheduler();
  auto s =
      ex::starts_on(a.loop.get_scheduler(), ex::starts_on(target, ex::just(7)));
  auto e = ex::env{ex::prop{ex::get_domain, Domain{}}, ex::prop{marker{}, 73},
                   ex::prop{ex::get_scheduler, a.loop.get_scheduler()}};
  auto check_route = [&]<class S>(S input) {
    if constexpr (requires { get(ex::get_env(input), e); })
      expect(get(ex::get_env(input), e) == target);
    else
      expect(false);
    trace record;
    auto observed = ex::let_value(
        std::move(input), [](auto &...) { return ex::read_env(probe{}); });
    auto op =
        ex::connect(std::move(observed), receiver<decltype(e)>{e, &record});
    ex::start(op);
    record.done.acquire();
    expect(record.delivery == b.driver.get_id());
    expect(record.callback == b.driver.get_id());
    expect(record.result == 73);
    expect(record.start && *record.start == target);
  };
  check_route(s);
  check_route(ex::select<0>(s));
  check_route(ex::into_variant(s));
  check_route(ex::then(s, [](int n) noexcept { return n; }));
}

template <class E> void run(transfer source, E env, worker &expected) {
  trace record;
  auto work = ex::let_value(std::move(source), [&](int &n) {
    record.callback = std::this_thread::get_id();
    return ex::then(ex::read_env(probe{}), [&, n](observation obs) noexcept {
      record.start = obs.start;
      return n;
    });
  });
  auto op = ex::connect(std::move(work), receiver<E>{env, &record});
  ex::start(op);
  record.done.acquire();
  expect(record.result == 7);
  expect(record.delivery == expected.driver.get_id());
  expect(record.callback == expected.driver.get_id());
  expect(!record.start.has_value());
}
} // namespace

int main() {
  "D1-D4 inherited transformation needs a proof for final domains"_test = [] {
    worker a, b;
    nested<ex::default_domain>(a, b);
    nested<passive>(a, b);
    nested<certified_final>(a, b);
    auto s = ex::continues_on(ex::just(7), a.loop.get_scheduler());
    hidden(s, ex::prop{ex::get_domain, passive_final{}});
    hidden(s, ex::prop{ex::get_domain, exact_final{}});
    hidden(s, ex::env{ex::prop{ex::get_domain, active_final{}},
                      ex::prop{destination{}, b.loop.get_scheduler()}});
    expect(get(ex::get_env(s), ex::prop{ex::get_domain, hidden_final{}}) ==
           a.loop.get_scheduler());
  };
  "R4-R5 let snapshots the predecessor's owned projection"_test = [] {
    worker a, b, c;
    auto e = ex::env{ex::prop{ex::get_domain, owned_redirect{}},
                     ex::prop{destination{}, b.loop.get_scheduler()},
                     ex::prop{ex::get_start_scheduler, c.loop.get_scheduler()}};
    auto input = ex::continues_on(ex::just(7), a.loop.get_scheduler());
    auto mapped = ex::then(input, [](int n) noexcept { return n; });
    hidden(mapped, e);
    hidden(ex::bulk(mapped, ex::seq, 2, [](int, int &) noexcept {}), e);
    hidden(ex::select<0>(input), e);
    hidden(ex::into_variant(input), e);
    hidden(ex::write_env(input, ex::env<>{}), e);
    auto work = ex::let_value(std::move(input),
                              [](int &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait(ex::write_env(std::move(work), e));
    expect(bool(r) >> fatal);
    expect(std::get<0>(*r).thread == b.driver.get_id());
    expect(!std::get<0>(*r).start);
  };
  "R5 nested projections preserve a borrowed receiver environment"_test = [] {
    worker a, b, c;
    auto e = ex::env{ex::prop{ex::get_domain, borrowed_redirect{}},
                     ex::prop{destination{}, b.loop.get_scheduler()},
                     ex::prop{ex::get_start_scheduler, c.loop.get_scheduler()}};
    auto work = ex::continues_on(ex::just(7), a.loop.get_scheduler()) |
                ex::then([](int n) noexcept { return n; }) |
                ex::then([](int n) noexcept { return n; });
    hidden(work, e);
    trace record;
    auto op = ex::connect(std::move(work), receiver<decltype(e)>{e, &record});
    ex::start(op);
    record.done.acquire();
    expect(record.delivery == b.driver.get_id());
    expect(record.result == 7);
  };
  "R4 error and stopped replacements mask the unrelated parent"_test = [] {
    worker a, b, c;
    auto env =
        ex::env{ex::prop{ex::get_domain, channel_redirect{}},
                ex::prop{destination{}, b.loop.get_scheduler()},
                ex::prop{ex::get_start_scheduler, c.loop.get_scheduler()}};
    auto observe = [&](auto source) {
      auto r = ex::sync_wait(ex::write_env(std::move(source), env));
      expect(bool(r) >> fatal);
      expect(std::get<0>(*r).thread == b.driver.get_id());
      expect(!std::get<0>(*r).start.has_value());
    };
    observe(ex::let_error(
        ex::continues_on(ex::just_error(9), a.loop.get_scheduler()),
        [](int &) { return ex::read_env(probe{}); }));
    observe(ex::let_stopped(
        ex::continues_on(ex::just_stopped(), a.loop.get_scheduler()),
        [] { return ex::read_env(probe{}); }));
    auto e = ex::env{ex::prop{ex::get_domain, intermediate{}},
                     ex::prop{destination{}, b.loop.get_scheduler()}};
    auto input = ex::continues_on(ex::just(7), a.loop.get_scheduler());
    hidden(input, e);
  };
  "R1-R6 same-type replacement never inherits a stale resource"_test = [] {
    worker a, b, c;
    auto source = ex::continues_on(ex::just(7), a.loop.get_scheduler());
    expect(get(ex::get_env(source), ex::env<>{}) == a.loop.get_scheduler());
    auto inspect =
        ex::env{ex::prop{ex::get_domain, inspect_replacement{}},
                ex::prop{destination{}, b.loop.get_scheduler()},
                ex::prop{ex::get_start_scheduler, c.loop.get_scheduler()}};
    hidden(source, inspect);
    run(source, inspect, b);
    for (auto *target : {&b, &a}) {
      auto env =
          ex::env{ex::prop{ex::get_domain, redirect{}},
                  ex::prop{destination{}, target->loop.get_scheduler()},
                  ex::prop{ex::get_start_scheduler, c.loop.get_scheduler()}};
      auto before = redirect::calls.load();
      hidden(source, env);
      auto mapped = source | ex::then([](int v) noexcept { return v; });
      hidden(mapped, env);
      auto outer =
          ex::env{ex::prop{ex::get_domain, replace_outer{}},
                  ex::prop{destination{}, target->loop.get_scheduler()}};
      hidden(mapped, outer);
      hidden(ex::write_env(source, ex::env<>{}), outer);
      hidden(ex::bulk(source, ex::seq, 2, [](int, int &) noexcept {}), outer);
      expect(get(ex::get_env(source)) == a.loop.get_scheduler());
      hidden(ex::bulk(mapped, ex::seq, 2, [](int, int &) noexcept {}), env);
      hidden(ex::select<0>(source), env);
      hidden(ex::into_variant(source), env);
      hidden(ex::stopped_as_optional(source), env);
      hidden(ex::write_env(source, env), ex::env<>{});
      hidden(ex::starts_on(c.loop.get_scheduler(), source), env);
      expect(redirect::calls.load() == before);
      run(source, env, *target);
      expect(redirect::calls.load() == before + 1);
    }
  };
}
