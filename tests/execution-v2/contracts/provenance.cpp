#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>
#include <tuple>
#include <utility>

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
};

struct branch {
  using sender_concept = ex::sender_tag;
  places where;
  bool second;
  places get_env() const noexcept { return where; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_error_t(long)>{};
  }

  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool second;
    void set_value() && noexcept {
      if (second)
        ex::set_error(std::move(r), 42L);
      else
        ex::set_value(std::move(r), 7);
    }
  };

  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(second ? where.b : where.a),
                       signal<R>{std::move(r), second});
  }
};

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

struct swap_types {
  long operator()(int i) const noexcept { return i; }
  int operator()(long i) const noexcept { return int(i); }
};

struct identity {
  template <class T> T operator()(T t) const noexcept { return t; }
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
struct unreachable {};

template <int N, class S> auto chain(S s) {
  if constexpr (N == 0)
    return s;
  else if constexpr (N % 4 == 2)
    return chain<N - 1>(ex::write_env(std::move(s), ex::prop{marker{}, 9}));
  else if constexpr (N % 4 == 3)
    return chain<N - 1>(ex::let_error(std::move(s), unreachable{}));
  else
    return chain<N - 1>(ex::then(std::move(s), swap_types{}));
}

struct local_domain : ex::default_domain {};

struct domain_only {
  local_domain
  query(ex::get_completion_domain_t<ex::set_value_t>) const noexcept {
    return {};
  }
};

template <bool Common> struct alternatives {
  using sender_concept = ex::sender_tag;
  scheduler target;
  bool second;

  auto get_env() const noexcept {
    if constexpr (Common)
      return ex::prop{ex::get_completion_scheduler<ex::set_value_t>, target};
    else
      return domain_only{};
  }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int),
                                     ex::set_value_t(long)>{};
  }

  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool second;
    void set_value() && noexcept {
      if (second)
        ex::set_value(std::move(r), 42L);
      else
        ex::set_value(std::move(r), 7);
    }
  };

  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(target), signal<R>{std::move(r), second});
  }
};

struct properties {
  std::stop_token token;
  scheduler current, delegate;

  template <class E> bool operator()(const E &e) const noexcept {
    static_assert(!requires { ex::get_start_scheduler(e); });
    static_assert(std::same_as<decltype(ex::get_domain(e)), local_domain>);
    return ex::get_stop_token(e) == token &&
           ex::get_allocator(e) == std::allocator<int>{} &&
           ex::get_scheduler(e) == current &&
           ex::get_delegation_scheduler(e) == delegate &&
           e.query(marker{}) == 73;
  }
};
} // namespace

int main() {
  "identity preserves the exact resource after recovery"_test = [] {
    both([](branch s, worker &target, worker &) {
      check(ex::then(recover(s), identity{}), target, true);
    });
  };

  "renaming follows the input signature through projections"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto mapped = ex::then(recover(s), swap_types{});
      auto projected = ex::write_env(std::move(mapped), ex::prop{marker{}, 9});
      auto pass = ex::let_error(std::move(projected),
                                [](auto &) { return ex::just(0); });
      check(ex::then(std::move(pass), identity{}), target, true);
    });
  };

  "distinct sites yielding int suppress parent start only"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto c = ex::upon_error(s, [](long) noexcept { return 7; });
      auto p = ex::write_env(std::move(c), ex::prop{marker{}, 9});
      check(ex::then(std::move(p), identity{}), target, false);
    });
  };

  "many inputs on one channel can still have different origins"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto c = ex::then(recover(s), [](auto) noexcept { return 7; });
      check(std::move(c), target, false);
    });
  };

  "an explicit hop establishes a new common scheduler"_test = [] {
    both([](branch s, worker &, worker &other) {
      auto c = ex::upon_error(s, [](long) noexcept { return 7; });
      check(ex::continues_on(std::move(c), other.loop.get_scheduler()), other,
            true);
    });
  };

  "a mapper exception follows its only throwing input"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto m = ex::then(
          recover(s), []<class T>(T x) noexcept(std::same_as<T, long>) -> int {
            if constexpr (std::same_as<T, int>)
              throw std::exception{};
            return int(x);
          });
      auto observed = ex::let_error(std::move(m), [&](std::exception_ptr &) {
        return ex::then(ex::read_env(probe{}), [&](observation o) noexcept {
          return o.start && *o.start == target.loop.get_scheduler() &&
                         o.thread == target.driver.get_id()
                     ? 42
                     : -1;
        });
      });
      auto r = ex::sync_wait(std::move(observed));
      expect(r && std::get<0>(*r) == 42);
    });
  };

  "ordinary synchronous work inherits an explicit parent"_test = [] {
    worker w;
    auto q = w.loop.get_scheduler();
    auto s =
        ex::let_value(ex::just(7), [](int &) { return ex::read_env(probe{}); });
    auto r = ex::sync_wait(
        ex::write_env(std::move(s), ex::prop{ex::get_start_scheduler, q}));
    expect(r && std::get<0>(*r).start == q);
  };

  "mixed chains preserve routes at depths one four and eight"_test = [] {
    both([](branch s, worker &target, worker &) {
      check(chain<1>(recover(s)), target, true);
      check(chain<4>(recover(s)), target, true);
      check(chain<8>(recover(s)), target, true);
      auto c = ex::upon_error(s, [](long) noexcept { return 7; });
      check(chain<4>(std::move(c)), target, false);
    });
  };

  "two throwing inputs share an ambiguous exception"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto m =
          ex::then(recover(s), [](auto) -> int { throw std::exception{}; });
      auto work = ex::let_error(std::move(m), [id = target.driver.get_id()](
                                                  std::exception_ptr &) {
        return ex::then(ex::read_env(probe{}), [id](observation o) noexcept {
          return !o.start && o.thread == id ? 42 : -1;
        });
      });
      auto r = ex::sync_wait(std::move(work));
      expect(r && std::get<0>(*r) == 42);
    });
  };

  "replacement and passthrough can collide"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto c = ex::let_error(s, [](long &) noexcept { return ex::just(7); });
      check(std::move(c), target, false);
    });
  };

  "a factory exception can collide with a replacement error"_test = [] {
    worker w;
    auto here = std::this_thread::get_id();
    for (bool fail : {false, true}) {
      auto s = ex::let_value(ex::just(), [&] {
        if (fail)
          throw std::exception{};
        return ex::continues_on(ex::just_error(std::make_exception_ptr(42)),
                                w.loop.get_scheduler());
      });
      auto work = ex::let_error(std::move(s), [](std::exception_ptr &) {
        return ex::read_env(probe{});
      });
      auto r = ex::sync_wait(std::move(work));
      expect(r && !std::get<0>(*r).start);
      expect(r && std::get<0>(*r).thread == (fail ? here : w.driver.get_id()));
    }
  };

  "an explicit channel covers both inputs even for void"_test = [] {
    worker w;
    for (bool alt : {false, true}) {
      auto c = ex::then(alternatives<true>{w.loop.get_scheduler(), alt},
                        [](auto) noexcept {});
      check(std::move(c), w, true);
    }
  };

  "a domain alone survives a collision together with forwarding queries"_test =
      [] {
        worker a, b;
        auto first = a.loop.get_scheduler(), second = b.loop.get_scheduler();
        std::stop_source stop;
        for (bool alt : {false, true}) {
          auto c = ex::then(alternatives<false>{first, alt},
                            [](auto) noexcept { return 7; });
          auto observed = ex::let_value(std::move(c), [&](int &) {
            return ex::read_env(properties{stop.get_token(), first, second});
          });
          auto parent =
              ex::env{ex::prop{ex::get_stop_token, stop.get_token()},
                      ex::prop{ex::get_allocator, std::allocator<int>{}},
                      ex::prop{ex::get_scheduler, first},
                      ex::prop{ex::get_delegation_scheduler, second},
                      ex::prop{marker{}, 73}};
          auto result =
              ex::sync_wait(ex::write_env(std::move(observed), parent));
          expect(result && std::get<0>(*result));
        }
      };

  "a nested start requirement needs an explicit override on conflict"_test =
      [] {
        both([](branch s, worker &, worker &other) {
          auto c = ex::upon_error(s, [](long) noexcept { return 7; });
          auto needs_start = [](int &) {
            return ex::read_env(ex::get_start_scheduler);
          };
          auto local =
              ex::prop{ex::get_start_scheduler, other.loop.get_scheduler()};
          static_assert(!ex::sender_in<decltype(ex::let_value(c, needs_start)),
                                       decltype(local)>);
          auto explicit_start = ex::let_value(
              c, [=](int &v) { return ex::write_env(needs_start(v), local); });
          auto r = ex::sync_wait(std::move(explicit_start));
          expect(r && std::get<0>(*r) == other.loop.get_scheduler());
        });
      };

  "recovery after transfer preserves the single replay site"_test = [] {
    both([](branch s, worker &, worker &other) {
      auto replay = ex::continues_on(s, other.loop.get_scheduler());
      auto recover_on_target =
          ex::upon_error(std::move(replay), [](long) noexcept { return 7; });
      check(std::move(recover_on_target), other, true);
    });
  };

  "an exception before replacement keeps the input conflict"_test = [] {
    both([](branch s, worker &target, worker &) {
      auto c = ex::upon_error(s, [](long) noexcept { return 7; });
      auto l =
          ex::let_value(std::move(c), [](int &) -> decltype(ex::just(false)) {
            throw std::exception{};
          });
      auto work = ex::let_error(std::move(l), [id = target.driver.get_id()](
                                                  std::exception_ptr &) {
        return ex::then(ex::read_env(probe{}), [id](observation o) noexcept {
          return !o.start && o.thread == id;
        });
      });
      auto result = ex::sync_wait(std::move(work));
      expect(result && std::get<0>(*result));
    });
  };
}
