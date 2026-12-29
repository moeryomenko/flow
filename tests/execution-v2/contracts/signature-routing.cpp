#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <thread>
#include <tuple>
#include <utility>

namespace {
namespace ex = flow::execution;
using namespace boost::ut;
using scheduler = decltype(std::declval<ex::run_loop &>().get_scheduler());
using int_key = ex::signature_scheduler_t<ex::set_error_t(int)>;
using long_key = ex::signature_scheduler_t<ex::set_error_t(long)>;

struct worker {
  ex::run_loop loop;
  std::jthread driver{[this] { loop.run(); }};
  ~worker() { loop.finish(); }
};

struct split {
  scheduler a, b;
  auto query(ex::get_completion_scheduler_t<ex::set_value_t>) const noexcept {
    return a;
  }
  auto query(ex::get_completion_scheduler_t<ex::set_error_t>) const noexcept {
    return b;
  }
};

struct route : ex::forwarding_query_t {};
struct distinct {
  scheduler a, b;
  auto query(int_key) const noexcept { return a; }
  template <class E>
    requires requires(const E &e) { e.query(route{}); }
  auto query(long_key, const E &e) const noexcept {
    return e.query(route{});
  }
};

struct invalid {
  scheduler a, b;
  int query(int_key) const noexcept { return 7; }
  scheduler query(long_key) const { throw 1; }
};

struct counted {
  scheduler a, b;
  int *reads;
  const scheduler &query(int_key) const noexcept {
    ++reads[0];
    return a;
  }
  const scheduler &query(long_key) const noexcept {
    ++reads[1];
    return b;
  }
};

struct stop_source {
  using sender_concept = ex::sender_tag;
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_stopped_t()>{};
  }
  scheduler target;
  auto get_env() const noexcept {
    return ex::prop{ex::signature_scheduler_t<ex::set_stopped_t()>{}, target};
  }
  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    void set_value() && noexcept { ex::set_stopped(std::move(r)); }
  };
  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(target), signal<R>{std::move(r)});
  }
};

struct pair_source {
  using sender_concept = ex::sender_tag;
  scheduler target;
  auto get_env() const noexcept {
    return ex::prop{ex::signature_scheduler_t<ex::set_value_t(int, long)>{},
                    target};
  }
  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    return ex::completion_signatures<ex::set_value_t(int &, const long &)>{};
  }
  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    void set_value() && noexcept {
      int i = 7;
      const long j = 42;
      ex::set_value(std::move(r), i, j);
    }
  };
  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(target), signal<R>{std::move(r)});
  }
};

struct consume_pair {
  void operator()(int &, const long &) const noexcept {}
  long operator()(int &&, long &&) const noexcept { return 0; }
};

struct common {
  scheduler a, b;
  int *queries;
  auto query(ex::get_completion_scheduler_t<ex::set_error_t>) const noexcept {
    return a;
  }
  auto query(int_key) const noexcept {
    ++*queries;
    return a;
  }
};

template <class Attr> struct source {
  using sender_concept = ex::sender_tag;
  Attr attrs;
  bool second;
  Attr get_env() const noexcept { return attrs; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (std::same_as<Attr, split>)
      return ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_error_t(long)>{};
    else if constexpr (std::same_as<Attr, counted>)
      return ex::completion_signatures<ex::set_error_t(int),
                                       ex::set_error_t(const int &),
                                       ex::set_error_t(long)>{};
    else
      return ex::completion_signatures<ex::set_error_t(int),
                                       ex::set_error_t(long)>{};
  }

  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool second;
    void set_value() && noexcept {
      if (second)
        ex::set_error(std::move(r), 42L);
      else if constexpr (std::same_as<Attr, split>)
        ex::set_value(std::move(r), 7);
      else
        ex::set_error(std::move(r), 7);
    }
  };

  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(second ? attrs.b : attrs.a),
                       signal<R>{std::move(r), second});
  }
};

template <class S, class Sig>
concept has_route = requires(const S &s) {
  ex::get_env(s).query(ex::signature_scheduler_t<Sig>{}, ex::env<>{});
};

auto check(worker &w, bool second) {
  return [expected = w.loop.get_scheduler(), id = w.driver.get_id(),
          second]<class T>(T &) {
    const bool match =
        std::this_thread::get_id() == id && (second == std::same_as<T, long>);
    return ex::then(ex::read_env(ex::get_start_scheduler),
                    [=](auto selected) noexcept {
                      return match && selected == expected &&
                                     std::this_thread::get_id() == id
                                 ? 42
                                 : -1;
                    });
  };
}

template <class S> void verify(S s) {
  auto result = ex::sync_wait(std::move(s));
  expect(result && std::get<0>(*result) == 42);
}
} // namespace

int main() {
  "let snapshots each decayed key once from temporary attributes"_test = [] {
    worker a, b;
    int reads[2]{};
    auto attrs = counted{a.loop.get_scheduler(), b.loop.get_scheduler(), reads};
    auto s = ex::let_error(source{attrs, false}, check(a, false));
    expect(reads[0] == 0 && reads[1] == 0);
    verify(std::move(s));
    expect(reads[0] == 1 && reads[1] == 1);
  };

  "two errors select distinct instances through write_env"_test = [] {
    worker a, b;
    auto first = a.loop.get_scheduler();
    auto second = b.loop.get_scheduler();
    expect(first != second);
    for (bool alt : {false, true}) {
      auto s = ex::write_env(source{distinct{first, second}, alt},
                             ex::prop{route{}, second});
      verify(ex::let_error(std::move(s), check(alt ? b : a, alt)));
    }
  };

  "throwing or non-scheduler queries leave the parent in place"_test = [] {
    worker a, b;
    auto first = a.loop.get_scheduler();
    auto second = b.loop.get_scheduler();
    for (bool alt : {false, true}) {
      auto s = ex::let_error(source{invalid{first, second}, alt}, [=](auto &) {
        return ex::then(
            ex::read_env(ex::get_start_scheduler),
            [=](auto sch) noexcept { return sch == first ? 42 : -1; });
      });
      verify(ex::write_env(std::move(s),
                           ex::prop{ex::get_start_scheduler, first}));
    }
  };

  "let_stopped uses the zero-argument key"_test = [] {
    worker a;
    auto sch = a.loop.get_scheduler();
    verify(ex::let_stopped(stop_source{sch}, [=] {
      return ex::then(
          ex::read_env(ex::get_start_scheduler),
          [=](auto actual) noexcept { return actual == sch ? 42 : -1; });
    }));
  };

  "channel scheduler wins without evaluating the extra query"_test = [] {
    worker a;
    int queries = 0;
    auto sch = a.loop.get_scheduler();
    verify(ex::let_error(source{common{sch, sch, &queries}, false},
                         check(a, false)));
    expect(queries == 0);
  };

  "then distinguishes mapper exceptions from predecessor errors"_test = [] {
    worker a, b;
    for (bool alt : {false, true}) {
      auto s = ex::then(
          source{split{a.loop.get_scheduler(), b.loop.get_scheduler()}, alt},
          [](int) -> int { throw 1; });
      static_assert(
          has_route<decltype(s), ex::set_error_t(std::exception_ptr)>);
      static_assert(has_route<decltype(s), ex::set_error_t(long)>);
      auto pass = ex::then(std::move(s), [](int v) noexcept { return v; });
      verify(ex::let_error(std::move(pass), check(alt ? b : a, alt)));
    }
  };

  "upon_error distinguishes original and recovered values"_test = [] {
    worker a, b;
    for (bool alt : {false, true}) {
      auto s = ex::upon_error(
          source{split{a.loop.get_scheduler(), b.loop.get_scheduler()}, alt},
          [](long v) noexcept { return v; });
      verify(ex::let_value(std::move(s), check(alt ? b : a, alt)));
    }
  };

  "two sites for the same value signature suppress the route"_test = [] {
    worker a, b;
    auto s = ex::upon_error(
        source{split{a.loop.get_scheduler(), b.loop.get_scheduler()}, true},
        [](long) noexcept { return 1; });
    static_assert(!has_route<decltype(s), ex::set_value_t(int)>);
    static_assert(!has_route<decltype(s), ex::set_value_t(float)>);
    expect(a.loop.get_scheduler() != b.loop.get_scheduler());
  };

  "upon_stopped maps a stopped key to a value"_test = [] {
    worker a;
    auto s = ex::upon_stopped(stop_source{a.loop.get_scheduler()},
                              []() noexcept { return 7; });
    verify(ex::let_value(std::move(s), check(a, false)));
  };

  "multi argument overload selection precedes decay and maps to void"_test =
      [] {
        worker a;
        auto sch = a.loop.get_scheduler();
        auto s = ex::then(pair_source{sch}, consume_pair{});
        static_assert(has_route<decltype(s), ex::set_value_t()>);
        static_assert(!has_route<decltype(s), ex::set_value_t(long)>);
        verify(ex::let_value(std::move(s), [sch, id = a.driver.get_id()] {
          return ex::then(ex::read_env(ex::get_start_scheduler),
                          [=](auto selected) noexcept {
                            return selected == sch &&
                                           std::this_thread::get_id() == id
                                       ? 42
                                       : -1;
                          });
        }));
      };

  "projection and mapping snapshot each decayed input once"_test = [] {
    worker a, b;
    int reads[2]{};
    auto attrs = counted{a.loop.get_scheduler(), b.loop.get_scheduler(), reads};
    auto s =
        ex::upon_error(source{attrs, true}, [](auto x) noexcept { return x; });
    auto work =
        ex::let_value(ex::write_env(std::move(s), ex::prop{route{}, attrs.b}),
                      check(b, true));
    expect(reads[0] == 0 && reads[1] == 0);
    verify(std::move(work));
    expect(reads[0] == 1 && reads[1] == 1);
  };

  "recovered keys can share one original error channel"_test = [] {
    worker a;
    int queries = 0;
    auto q = a.loop.get_scheduler();
    for (bool alt : {false, true}) {
      auto s = ex::upon_error(source{common{q, q, &queries}, alt},
                              [](auto x) noexcept { return x; });
      auto projected = ex::write_env(std::move(s), ex::prop{route{}, q});
      auto pass = ex::let_error(std::move(projected),
                                [](auto &) { return ex::just(); });
      auto merged = ex::then(std::move(pass), [](auto) noexcept { return 7; });
      verify(ex::let_value(std::move(merged), check(a, false)));
    }
    expect(queries == 0);
  };
}
