#pragma once

#include <boost/ut.hpp>
#include <concepts>
#include <exception>
#include <flow/execution.hpp>
#include <optional>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace routing {
namespace ex = flow::execution;
using boost::ut::expect;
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
  auto query(ex::get_completion_scheduler_t<ex::set_stopped_t>) const noexcept {
    return b;
  }
};

template <bool Stop> struct source {
  using sender_concept = ex::sender_tag;
  places where;
  bool second;
  places get_env() const noexcept { return where; }

  template <class Self, class... E>
  static consteval auto get_completion_signatures() {
    if constexpr (Stop)
      return ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_stopped_t()>{};
    else
      return ex::completion_signatures<ex::set_value_t(int),
                                       ex::set_error_t(long)>{};
  }

  template <class R> struct signal {
    using receiver_concept = ex::receiver_tag;
    R r;
    bool second;
    void set_value() && noexcept {
      if (second) {
        if constexpr (Stop)
          ex::set_stopped(std::move(r));
        else
          ex::set_error(std::move(r), 42L);
      } else
        ex::set_value(std::move(r), 7);
    }
  };

  template <class R> auto connect(R r) && {
    return ex::connect(ex::schedule(second ? where.b : where.a),
                       signal<R>{std::move(r), second});
  }
};

using branch = source<false>;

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

inline auto recover(branch s) {
  return ex::upon_error(s, [](long e) noexcept { return e; });
}

inline auto collision(branch s) {
  return ex::upon_error(s, [](long) noexcept { return 7; });
}

struct inspect_start {
  auto operator()(auto &...) const {
    return ex::read_env(ex::get_start_scheduler);
  }
};

using parent_env =
    decltype(ex::prop{ex::get_start_scheduler, std::declval<scheduler>()});

template <class S>
constexpr bool reads_start =
    ex::sender_in<decltype(ex::let_value(std::declval<S>(), inspect_start{})),
                  parent_env>;
} // namespace routing
