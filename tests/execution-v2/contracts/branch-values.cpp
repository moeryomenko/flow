#include <boost/ut.hpp>
#include <flow/execution.hpp>

#include <concepts>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {
namespace ex = flow::execution;
struct failure {};
struct invalid {};
struct factory {
  int *built;
  int *ran;
  bool fail;
  template <class S> auto operator()(S s) && {
    ++*built;
    if (fail)
      throw failure{};
    return std::move(s) | ex::then([n = ran](std::unique_ptr<int> p) {
             ++*n;
             return *p;
           });
  }
};

struct connect_failure {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
  template <class R>
  auto connect(R r) && -> decltype(ex::connect(ex::just(7), std::move(r))) {
    throw failure{};
  }
};

struct receiver_sensitive {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int)>{};
  }
  template <class R>
  auto connect(R r) && noexcept(std::is_empty_v<R>)
      -> decltype(ex::connect(ex::just(7), std::move(r))) {
    if constexpr (std::is_empty_v<R>)
      return ex::connect(ex::just(7), std::move(r));
    else
      throw failure{};
  }
};

template <bool Explicit> struct borrowed {
  borrowed() = default;
  explicit(Explicit) borrowed(const borrowed &) noexcept {}
  borrowed(borrowed &&) { throw failure{}; }
};

struct overloaded_copy {
  overloaded_copy() = default;
  explicit overloaded_copy(overloaded_copy &) noexcept {}
  overloaded_copy(const overloaded_copy &) { throw failure{}; }
  overloaded_copy(overloaded_copy &&) noexcept = default;
};

struct observations {
  int errors = 0, stopped = 0, values = 0, code = 0;
};
struct sink {
  using receiver_concept = ex::receiver_tag;
  observations *e;
  void set_value(int) && noexcept { ++e->values; }
  void set_error(int x) && noexcept {
    ++e->errors;
    e->code = x;
  }
  void set_error(std::exception_ptr x) && noexcept {
    ++e->errors;
    try {
      std::rethrow_exception(x);
    } catch (const failure &) {
      e->code = 42;
    } catch (...) {
      e->code = -1;
    }
  }
  void set_stopped() && noexcept { ++e->stopped; }
};

struct capture {
  bool *armed;
  explicit capture(bool &flag) : armed(&flag) {}
  capture(capture &&other) : armed(other.armed) {
    if (*armed)
      throw failure{};
  }
};

struct marker : ex::forwarding_query_t {};
struct environment_query {
  ex::inplace_stop_token token;
  template <class E>
    requires requires(const E &e) {
      e.query(marker{});
      ex::get_allocator(e);
      ex::get_scheduler(e);
    }
  int operator()(const E &e) const noexcept {
    return ex::get_stop_token(e) == token &&
                   ex::get_allocator(e) == std::allocator<int>{} &&
                   ex::get_scheduler(e) == ex::inline_scheduler{}
               ? e.query(marker{})
               : -1;
  }
};

struct empty_sink {
  using receiver_concept = ex::receiver_tag;
  void set_value() && noexcept {}
};

template <std::size_t N> struct payload {
  char bytes[N];
};

template <std::size_t N> consteval std::size_t operation_size() {
  using T = payload<N>;
  auto s = ex::if_then_else(
      ex::just(T{}), [](const T &) noexcept { return true; },
      ex::then([](T &&) noexcept {}), ex::then([](T &&) noexcept {}));
  using Op = ex::connect_result_t<decltype(s), empty_sink>;
  static_assert(!std::is_move_constructible_v<Op>);
  static_assert(
      std::same_as<ex::completion_signatures_of_t<decltype(s), ex::env<>>,
                   ex::completion_signatures<ex::set_value_t()>>);
  return sizeof(Op);
}

static_assert(operation_size<64>() < operation_size<4096>());
static_assert(operation_size<4096>() < 2 * sizeof(payload<4096>));
static_assert(operation_size<65536>() < 2 * sizeof(payload<65536>));

struct counts {
  int moves{}, copies{};
};
struct tracked {
  counts *log;
  explicit tracked(counts &c) noexcept : log(&c) {}
  tracked(const tracked &v) noexcept : log(v.log) { ++log->copies; }
  tracked(tracked &&v) noexcept : log(v.log) { ++log->moves; }
};

struct throwing_bool {
  operator bool() const { throw failure{}; }
};

struct stopping_sink : sink {
  ex::inplace_stop_token token;
  auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
};

template <class S> struct observed_sender {
  using sender_concept = ex::sender_tag;
  S source;
  std::weak_ptr<int> owner;
  bool *expired;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures_of_t<S, E...>{};
  }
  template <class R> auto connect(R r) && {
    *expired = owner.expired();
    return ex::connect(std::move(source), std::move(r));
  }
};

struct reset_sink {
  using receiver_concept = ex::receiver_tag;
  void *state;
  void (*reset)(void *);
  int *result;
  void set_value(int n) && noexcept {
    *result = n;
    reset(state);
  }
  void set_error(std::exception_ptr) && noexcept {
    *result = -1;
    reset(state);
  }
};

using unreachable = decltype(ex::if_then_else(
    ex::just(7), [](int) { return true; }, ex::then([](int) {}), invalid{}));
static_assert(!ex::sender_in<unreachable, ex::env<>>);
using bad =
    decltype(ex::if_then_else(ex::just(7), invalid{}, invalid{}, invalid{}));
static_assert(!ex::sender_in<bad, ex::env<>>);
using pass = decltype(ex::if_then_else(ex::just_error(7), invalid{}, invalid{},
                                       invalid{}));
static_assert(std::same_as<ex::completion_signatures_of_t<pass, ex::env<>>,
                           ex::completion_signatures<ex::set_error_t(int)>>);
} // namespace

int main() {
  using namespace boost::ut;
  "C1 lazy selection, identical arms and move-only payload"_test = [] {
    for (bool pick : {true, false}) {
      int preds = 0, left = 0, right = 0, runs = 0;
      auto s = ex::just(std::make_unique<int>(17)) |
               ex::if_then_else(
                   [&, token = std::make_unique<int>(17)](const auto &p) {
                     ++preds;
                     return *p == *token && pick;
                   },
                   factory{&left, &runs, !pick}, factory{&right, &runs, pick});
      static_assert(
          std::same_as<ex::tag_of_t<decltype(s)>, ex::if_then_else_t>);
      (void)ex::get_env(s);
      expect(preds == 0 && left == 0 && right == 0 && runs == 0);
      auto r = ex::sync_wait(std::move(s));
      expect(r && std::get<0>(*r) == 17);
      expect(preds == 1 && left == int(pick) && right == int(!pick) &&
             runs == 1);
    }
  };
  "C2 zero and multiple arguments, reusable closure"_test = [] {
    auto add = ex::then([](int a, int b) { return a + b; });
    auto sub = ex::then([](int a, int b) { return a - b; });
    auto choose =
        ex::if_then_else([](int a, int b) { return a < b; }, add, sub);
    auto a = ex::sync_wait(ex::just(2, 3) | choose);
    auto b = ex::sync_wait(ex::just(9, 2) | choose);
    expect(a && b && std::get<0>(*a) == 5 && std::get<0>(*b) == 7);
    auto c = ex::sync_wait(ex::if_then_else(
        ex::just(), [] { return false; }, ex::then([] { return 1; }),
        ex::then([] { return 8; })));
    expect(c && std::get<0>(*c) == 8);
  };
  "C3 upstream error and stop bypass all user code"_test = [] {
    observations e;
    auto err = ex::connect(
        ex::just_error(9) | ex::if_then_else(invalid{}, invalid{}, invalid{}),
        sink{&e});
    auto stop = ex::connect(
        ex::just_stopped() | ex::if_then_else(invalid{}, invalid{}, invalid{}),
        sink{&e});
    ex::start(err);
    ex::start(stop);
    expect(e.errors == 1 && e.code == 9 && e.stopped == 1 && e.values == 0);
  };
  "C4 predicate and factory failures are delivered once"_test = [] {
    for (bool in_pred : {true, false}) {
      observations e;
      int built = 0, runs = 0;
      auto s = ex::just(std::make_unique<int>(5)) |
               ex::if_then_else(
                   [in_pred](const auto &) {
                     if (in_pred)
                       throw failure{};
                     return true;
                   },
                   factory{&built, &runs, true}, factory{&built, &runs, false});
      auto op = ex::connect(std::move(s), sink{&e});
      expect(e.errors == 0 && built == 0 && runs == 0);
      ex::start(op);
      expect(e.errors == 1 && e.code == 42 && e.stopped == 0 && e.values == 0);
      expect(built == int(!in_pred) && runs == 0);
    }
  };

  "C5 selected connect failure reaches set_error"_test = [] {
    observations e;
    auto s =
        ex::just(1) | ex::if_then_else([](int) { return true; },
                                       [](auto) { return connect_failure{}; },
                                       ex::then([](int v) { return v; }));
    auto op = ex::connect(std::move(s), sink{&e});
    ex::start(op);
    expect(e.errors == 1 && e.code == 42 && e.values == 0 && e.stopped == 0);
  };
  "C6 selected terminal channels are preserved"_test = [] {
    observations e;
    for (bool pick : {true, false}) {
      auto s = ex::just(pick) |
               ex::if_then_else([](bool b) { return b; },
                                [](auto) { return ex::just_error(23); },
                                [](auto) { return ex::just_stopped(); });
      auto op = ex::connect(std::move(s), sink{&e});
      ex::start(op);
    }
    expect(e.errors == 1 && e.code == 23 && e.values == 0 && e.stopped == 1);
  };

  "C7 repeated composition and move-only arms"_test = [] {
    auto pass_value = ex::then([](int n) noexcept { return n; });
    auto choose = ex::if_then_else([](const int &n) { return n > 0; },
                                   pass_value, pass_value);
    auto step = choose | ex::then([](int n) { return n + 1; });
    for (int i : {-1, 41}) {
      auto r = ex::sync_wait(ex::just(i) | step);
      expect(r && std::get<0>(*r) == i + 1);
    }
    auto arm = [](int v) {
      return [p = std::make_unique<int>(v)](auto seed) mutable {
        return std::move(seed) |
               ex::then([q = std::move(p)](int i) { return *q + i; });
      };
    };
    auto r =
        ex::sync_wait(ex::just(40) | ex::if_then_else([](int) { return false; },
                                                      arm(1), arm(2)));
    expect(r && std::get<0>(*r) == 42);
  };
  "C8 capture failure follows predicate and bypasses both factories"_test = [] {
    bool armed = false;
    int calls = 0;
    observations e;
    int factories = 0;
    auto arm = [&](auto &&) noexcept {
      ++factories;
      return ex::just(7);
    };
    auto s = ex::just(capture{armed}) | ex::if_then_else(
                                            [&](const capture &) noexcept {
                                              ++calls;
                                              return true;
                                            },
                                            arm, arm);
    auto op = ex::connect(std::move(s), sink{&e});
    armed = true;
    ex::start(op);
    expect(calls == 1 && !factories && e.errors == 1 && e.code == 42 &&
           !e.stopped && !e.values);
  };
  "C9 both arms discover the projected receiver environment"_test = [] {
    ex::inplace_stop_source source;
    auto token = source.get_token();
    auto s = ex::just() |
             ex::if_then_else([] { return true; },
                              [token](auto) {
                                return ex::read_env(environment_query{token});
                              },
                              ex::then([] { return -1; }));
    auto e =
        ex::env{ex::prop{marker{}, 73}, ex::prop{ex::get_stop_token, token},
                ex::prop{ex::get_allocator, std::allocator<int>{}},
                ex::prop{ex::get_scheduler, ex::inline_scheduler{}}};
    static_assert(!ex::sender_in<decltype(s), ex::env<>>);
    static_assert(ex::sender_in<decltype(s), decltype(e)>);
    using sigs = ex::completion_signatures_of_t<decltype(s), decltype(e)>;
    static_assert(std::same_as<sigs, ex::completion_signatures<
                                         ex::set_value_t(int),
                                         ex::set_error_t(std::exception_ptr)>>);
    auto r = ex::sync_wait(ex::write_env(std::move(s), e));
    expect(r && std::get<0>(*r) == 73);
  };
  "C10 terminal delivery may destroy the enclosing operation"_test = [] {
    for (bool fail : {false, true}) {
      int result = 0;
      auto arm = ex::then([](int n) { return n; });
      auto s = ex::just(42) | ex::if_then_else(
                                  [fail](int) {
                                    if (fail)
                                      throw failure{};
                                    return true;
                                  },
                                  arm, arm);
      using op = ex::connect_result_t<decltype(s), reset_sink>;
      static_assert(!std::is_move_constructible_v<op>);
      std::optional<op> active;
      auto reset = [](void *p) {
        static_cast<std::optional<op> *>(p)->reset();
      };
      auto make = [&] {
        return ex::connect(std::move(s), reset_sink{&active, reset, &result});
      };
      struct init {
        decltype(make) &factory;
        operator op() && { return factory(); }
      };
      active.emplace(init{make});
      ex::start(*active);
      expect(!active && result == (fail ? -1 : 42));
    }
  };

  "C11 deferred delivery owns the selected payload"_test = [] {
    ex::run_loop loop;
    observations e;
    auto p = std::make_shared<int>(42);
    std::weak_ptr<int> weak = p;
    int delivered = 0;
    auto arm = ex::continues_on(loop.get_scheduler()) |
               ex::then([&](std::shared_ptr<int> value) {
                 delivered = *value;
                 return delivered;
               });
    {
      auto s = ex::just(std::move(p)) |
               ex::if_then_else([](const auto &) { return false; }, arm, arm);
      auto op = ex::connect(std::move(s), sink{&e});
      ex::start(op);
      expect(!weak.expired() && !delivered && !e.values);
      loop.finish();
      loop.run();
      expect(delivered == 42 && e.values == 1 && !e.errors && !e.stopped);
    }
    expect(weak.expired());
  };
  "C12 predicate and factory borrow a live predecessor before connect"_test =
      [] {
        auto owner = std::make_shared<int>(42);
        std::weak_ptr<int> weak = owner;
        bool predicate = false, factory_alive = false, released = false;
        auto child =
            ex::just() |
            ex::then([p = std::move(owner)]() noexcept -> int & { return *p; });
        auto arm = [&](auto seed) {
          factory_alive = !weak.expired();
          return observed_sender{std::move(seed), weak, &released};
        };
        auto s = std::move(child) | ex::if_then_else(
                                        [&](const int &v) {
                                          auto live = weak.lock();
                                          predicate = live && live.get() == &v;
                                          return false;
                                        },
                                        arm, arm);
        auto result = ex::sync_wait(std::move(s));
        expect(predicate && factory_alive && released && weak.expired());
        expect(result && std::get<0>(*result) == 42);
      };

  "C13 selection adds no payload copies or intermediate sender moves"_test =
      [] {
        counts log, at_predicate, at_factory, at_handler;
        auto child =
            ex::just() | ex::then([&]() noexcept { return tracked{log}; });
        auto handler =
            ex::then([&](tracked &&v) noexcept { at_handler = *v.log; });
        auto arm = [&](auto &&seed) noexcept {
          at_factory = log;
          return std::move(seed) | handler;
        };
        auto s = std::move(child) | ex::if_then_else(
                                        [&](const tracked &v) noexcept {
                                          at_predicate = *v.log;
                                          return true;
                                        },
                                        arm, arm);
        auto op = ex::connect(std::move(s), empty_sink{});
        ex::start(op);
        expect(!at_predicate.moves && !at_predicate.copies);
        expect(at_factory.moves > 0 && !at_factory.copies);
        expect(at_handler.moves >= at_factory.moves && !log.copies);
        // Compare with the same factory and ordinary connect on this toolchain.
        const auto overhead = at_handler.moves - at_factory.moves;
        log = {};
        auto reference = arm(ex::just(tracked{log}));
        auto direct = ex::connect(std::move(reference), empty_sink{});
        ex::start(direct);
        expect(overhead == at_handler.moves - at_factory.moves);
      };

  "C14 throwing predicate conversion and connect remain reachable"_test = [] {
    auto arm = ex::then([](int v) noexcept { return v; });
    auto pred = [](int) noexcept { return true; };
    auto conversion = ex::if_then_else(
        ex::just(7), [](int) noexcept { return throwing_bool{}; }, arm, arm);
    auto nested = ex::if_then_else(
        ex::just(7), pred, [](auto &&) noexcept { return connect_failure{}; },
        arm);
    auto factory_error = ex::if_then_else(
        ex::just(7), pred,
        [](auto &&) -> decltype(ex::just(7)) { throw failure{}; }, arm);
    auto check = [](auto s) {
      using Expected =
          ex::completion_signatures<ex::set_value_t(int),
                                    ex::set_error_t(std::exception_ptr)>;
      static_assert(
          std::same_as<ex::completion_signatures_of_t<decltype(s), ex::env<>>,
                       Expected>);
      observations e;
      auto op = ex::connect(std::move(s), sink{&e});
      ex::start(op);
      expect(e.errors == 1 && e.code == 42 && !e.stopped && !e.values);
    };
    check(std::move(conversion));
    check(std::move(nested));
    check(std::move(factory_error));
  };

  "C15 deferred branch observes cancellation once"_test = [] {
    ex::run_loop loop;
    ex::inplace_stop_source source;
    observations e;
    auto arm = ex::continues_on(loop.get_scheduler());
    auto s = ex::just(42) |
             ex::if_then_else([](int) noexcept { return true; }, arm, arm);
    auto op =
        ex::connect(std::move(s), stopping_sink{{&e}, source.get_token()});
    ex::start(op);
    expect(!e.values && !e.errors && !e.stopped);
    source.request_stop();
    loop.finish();
    loop.run();
    expect(!e.values && !e.errors && e.stopped == 1);
  };

  "C16 a connection can depend on the receiver layout"_test = [] {
    auto arm = [](auto) noexcept { return receiver_sensitive{}; };
    auto s = ex::if_then_else(
        ex::just(7), [](int) noexcept { return false; }, arm, arm);
    observations e;
    auto op = ex::connect(std::move(s), sink{&e});
    ex::start(op);
    expect(e.errors == 1 && e.code == 42 && !e.stopped && !e.values);
  };

  "C17 capture of a borrowed value accounts for optional moves"_test = [] {
    auto check = []<class T>(T &input) {
      auto source =
          ex::just() | ex::then([&]() noexcept -> T & { return input; });
      auto arm = [](auto) noexcept { return ex::just(7); };
      auto s = ex::if_then_else(
          std::move(source), [](const T &) noexcept { return true; }, arm, arm);
      static_assert(
          std::same_as<
              ex::completion_signatures_of_t<decltype(s), ex::env<>>,
              ex::completion_signatures<ex::set_value_t(int),
                                        ex::set_error_t(std::exception_ptr)>>);
      observations e;
      auto op = ex::connect(std::move(s), sink{&e});
      ex::start(op);
      expect(e.values + e.errors == 1 && !e.stopped &&
             (!e.errors || e.code == 42));
    };
    borrowed<true> direct;
    borrowed<false> implicit;
    check(direct);
    check(implicit);
  };

  "C18 array references decay to borrowed pointers in the seed"_test = [] {
    int input[]{42};
    auto source =
        ex::just() | ex::then([&]() noexcept -> int (&)[1] { return input; });
    auto arm = ex::then([](int *p) noexcept { return *p; });
    auto s = ex::if_then_else(
        std::move(source), [](int *const &p) noexcept { return *p > 0; }, arm,
        arm);
    auto result = ex::sync_wait(std::move(s));
    expect(result && std::get<0>(*result) == 42);
  };

  "C19 capture uses the constructor selected by direct initialization"_test =
      [] {
        overloaded_copy input;
        auto source =
            ex::just() |
            ex::then([&]() noexcept -> overloaded_copy & { return input; });
        auto arm = [](auto) noexcept { return ex::just(7); };
        auto s = ex::if_then_else(
            std::move(source), [](const auto &) noexcept { return true; }, arm,
            arm);
        static_assert(
            std::same_as<ex::completion_signatures_of_t<decltype(s), ex::env<>>,
                         ex::completion_signatures<ex::set_value_t(int)>>);
        auto result = ex::sync_wait(std::move(s));
        expect(result && std::get<0>(*result) == 7);
      };

  "C20 volatile input stays qualified during selection"_test = [] {
    volatile int input = 5;
    auto source = ex::just() |
                  ex::then([&]() noexcept -> volatile int & { return input; });
    auto arm = ex::then([](int v) noexcept { return v + 1; });
    auto s = ex::if_then_else(
        std::move(source),
        [&](const volatile int &v) noexcept { return &v == &input; }, arm,
        ex::then([](int) noexcept { return 0; }));
    auto result = ex::sync_wait(std::move(s));
    expect(result && std::get<0>(*result) == 6);
  };
}
