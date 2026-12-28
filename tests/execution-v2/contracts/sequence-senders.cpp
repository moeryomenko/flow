#include "bounded-support.hpp"
#include <array>
#include <boost/ut.hpp>

using namespace boost::ut;
using namespace test_support;

struct results {
  int offers{}, sum{}, success{}, errors{}, stopped{};
};
struct terminal {
  using receiver_concept = ex::receiver_tag;
  results *out;
  std::stop_token token;
  auto get_env() const noexcept { return root_environment(token); }
  void set_value() && noexcept { ++out->success; }
  template <class E> void set_error(E &&) && noexcept { ++out->errors; }
  void set_stopped() && noexcept { ++out->stopped; }
};
struct sum_sink : terminal {
  template <class S> auto set_next(S item) {
    ++out->offers;
    return ex::then(std::move(item),
                    [p = out](int i) noexcept { p->sum += i; });
  }
};
struct slow_sink : terminal {
  completion_gate *gate;
  std::atomic<int> *retired;
  template <class S> auto set_next(S) {
    ++out->offers;
    return gated_process{gate, retired, true};
  }
};
struct throw_sink : terminal {
  template <class S> inline_process set_next(S) {
    ++out->offers;
    throw std::runtime_error("ack factory");
  }
};
struct invalid_sink : terminal {
  template <class S> int set_next(S) { return 1; }
};
static_assert(
    !std::invocable<ex::set_next_t, invalid_sink &, decltype(ex::just(1))>);
static_assert(ex::sequence_sender<decltype(ex::iterate(std::vector<int>{}))>);
static_assert(!ex::sequence_sender<decltype(ex::just(1))>);

struct wrong_ack : terminal {
  auto set_next(auto) { return ex::just(1); }
};
struct no_error : terminal {
  auto set_next(auto) { return ex::just(); }
  void set_error(auto &&) && = delete;
};
struct missing_connect {
  using sender_concept = ex::sender_tag;
  template <class Self, class Env>
  static consteval auto get_completion_signatures() {
    return channels<>{};
  }
};
struct disconnected : terminal {
  auto set_next(auto) { return missing_connect{}; }
};
struct environment_ack {
  using sender_concept = ex::sender_tag;
  template <class Self, class Env>
  static consteval auto get_completion_signatures() {
    if constexpr (requires(const Env &e) {
                    e.query(ex::detail::retirement_query{});
                  })
      return channels<int>{};
    else
      return channels<>{};
  }
};
struct wrong_environment : terminal {
  auto set_next(auto) { return environment_ack{}; }
};
using one = decltype(ex::sequence_one(ex::just(1)));
using many = decltype(ex::iterate(std::vector<int>{}));
using mapped =
    decltype(ex::transform_each(std::declval<many>(), [](int i) { return i; }));
template <class R>
concept rejected = !std::invocable<ex::subscribe_t, one, R> &&
                   !std::invocable<ex::subscribe_t, many, R> &&
                   !std::invocable<ex::subscribe_t, mapped, R>;
static_assert(rejected<wrong_ack> && rejected<invalid_sink> &&
              rejected<terminal>);
static_assert(rejected<wrong_environment> && rejected<no_error> &&
              rejected<disconnected>);
static_assert(
    !std::invocable<ex::set_next_t, wrong_ack &, decltype(ex::just(1))>);
static_assert(std::invocable<ex::subscribe_t, one, sum_sink>);
static_assert(std::invocable<ex::subscribe_t, many, sum_sink>);

struct throwing_move {
  throwing_move(const throwing_move &) = default;
  throwing_move(throwing_move &&) noexcept(false);
  int operator()(int) const;
};
template <class F>
concept can_map = requires(many source, F fn) {
  ex::transform_each(std::move(source), std::move(fn));
};
static_assert(std::copy_constructible<throwing_move> &&
              !can_map<throwing_move>);
static_assert(can_map<decltype([](int v) { return v; })>);

struct failed_connect : terminal {
  auto set_next(auto) { return failing_process{}; }
};
struct retained_sink : terminal {
  flow::native_detail::detail::child_retirement **hold;
  auto set_next(auto) {
    ++out->offers;
    return ex::then(ex::read_env([p = hold](const auto &env) noexcept {
                      *p = &env.query(ex::detail::retirement_query{});
                      (*p)->retain();
                      return 0;
                    }),
                    [](int) noexcept {});
  }
};
struct event_source {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class R> auto subscribe(R r) && {
    return ex::subscribe(ex::sequence_one(ex::just(17)), std::move(r));
  }
};
struct destroying_sink : sum_sink {
  void *owner;
  void (*destroy)(void *) noexcept;
  void set_value() && noexcept {
    ++out->success;
    destroy(owner);
  }
};
struct typed_sink : terminal {
  auto set_next(auto item) {
    return ex::then(std::move(item), [](int) noexcept {});
  }
  void set_error(ex::consumption_error<int> error) && noexcept {
    if (error.index == 0 && error.cause == 19 &&
        error.phase == ex::consumption_phase::process)
      ++out->errors;
  }
  void set_error(ex::consumption_error<std::exception_ptr>) && noexcept {
    std::terminate();
  }
};

int main() {
  "single and pull stop before any offer and wait through retention"_test = [] {
    auto check = [](auto source, bool pre) {
      results r;
      std::stop_source stop;
      flow::native_detail::detail::child_retirement *hold{};
      auto op = ex::subscribe(std::move(source),
                              retained_sink{{&r, stop.get_token()}, &hold});
      if (pre)
        stop.request_stop();
      ex::start(op);
      if (!pre) {
        expect(hold && !r.success && !r.stopped && r.offers == 1);
        stop.request_stop();
        expect(r.stopped == 0);
        hold->release();
      }
      expect(r.offers == int(!pre) && r.stopped == 1 && !r.success &&
             !r.errors);
    };
    for (bool pre : {false, true}) {
      check(ex::sequence_one(ex::just(2)), pre);
      check(ex::iterate(std::vector{1, 2}), pre);
    }
  };
  "single stop wins over a late successful acknowledgement"_test = [] {
    results r;
    completion_gate gate;
    std::stop_source stop;
    struct ignores_stop : terminal {
      completion_gate *gate;
      auto set_next(decltype(ex::just(1))) {
        ++out->offers;
        return gated_process{gate, nullptr, false};
      }
    };
    auto op = ex::subscribe(ex::sequence_one(ex::just(1)),
                            ignores_stop{{&r, stop.get_token()}, &gate});
    ex::start(op);
    stop.request_stop();
    expect(r.offers == 1 && !r.stopped && !r.success);
    expect(gate.complete_one());
    expect(r.stopped == 1 && !r.success && !r.errors);
  };

  "single item propagates typed failure and setup errors"_test = [] {
    results r;
    auto item = ex::just_error(19);
    auto op =
        ex::subscribe(ex::sequence_one(std::move(item)), typed_sink{{&r, {}}});
    ex::start(op);
    expect(r.errors == 1 && !r.success);
    auto throwing =
        ex::subscribe(ex::sequence_one(ex::just(1)), throw_sink{{&r, {}}});
    ex::start(throwing);
    auto failed =
        ex::subscribe(ex::sequence_one(ex::just(1)), failed_connect{{&r, {}}});
    ex::start(failed);
    auto pull =
        ex::subscribe(ex::iterate(std::vector{1}), failed_connect{{&r, {}}});
    ex::start(pull);
    expect(r.errors == 4 && !r.success && !r.stopped);
  };
  "custom push and pull may destroy their subscription at terminal entry"_test =
      [] {
        auto check = [](auto source, int expected) {
          results r;
          using Op = decltype(ex::subscribe(std::move(source),
                                            std::declval<destroying_sink>()));
          std::optional<Op> owner;
          owner.emplace(ex::detail::emplace_operation{[&] {
            return ex::subscribe(
                std::move(source),
                destroying_sink{{{&r, {}}}, &owner, [](void *p) noexcept {
                                  static_cast<std::optional<Op> *>(p)->reset();
                                }});
          }});
          ex::start(*owner);
          expect(!owner && r.success == 1 && r.sum == expected);
        };
        check(event_source{}, 17);
        check(ex::iterate(std::vector{1, 2}), 3);
      };
  "move-only payload and long inline sequences"_test = [] {
    std::vector<std::unique_ptr<int>> v;
    v.push_back(std::make_unique<int>(11));
    results r;
    auto op = ex::subscribe(
        ex::transform_each(ex::iterate(std::move(v)),
                           [](std::unique_ptr<int> x) noexcept { return *x; }),
        sum_sink{{&r, {}}});
    ex::start(op);
    expect(r.success == 1 && r.sum == 11);
    auto many_items = ex::subscribe(ex::iterate(std::vector<int>(50000, 1)),
                                    sum_sink{{&r, {}}});
    ex::start(many_items);
    expect(r.success == 2 && r.sum == 50011);
  };

  "pre-stopped pull sequence never calls the source"_test = [] {
    results r;
    int pulls = 0;
    std::stop_source stop;
    stop.request_stop();
    auto seq = ex::from_next<int>([&] {
      ++pulls;
      return inline_next<int>{{}};
    });
    auto op = ex::subscribe(std::move(seq), sum_sink{{&r, stop.get_token()}});
    ex::start(op);
    expect(!pulls && r.stopped == 1 && !r.offers && !r.errors && !r.success);
  };
  "single lazy sender uses the sequence protocol independently"_test = [] {
    results r;
    auto op = ex::subscribe(ex::sequence_one(ex::just(7)), sum_sink{{&r, {}}});
    expect(r.offers == 0);
    ex::start(op);
    expect(r.offers == 1 && r.sum == 7 && r.success == 1);
  };
  "empty and mapped sequences"_test = [] {
    for (int n : {0, 3}) {
      results r;
      auto seq = ex::transform_each(ex::iterate(std::vector<int>(n, 2)),
                                    [](int x) noexcept { return x * 3; });
      auto op = ex::subscribe(std::move(seq), sum_sink{{&r, {}}});
      expect(r.offers == 0);
      ex::start(op);
      expect(r.sum == 6 * n && r.offers == n && r.success == 1 && !r.errors);
    }
  };
  "one acknowledgement at a time including retirement"_test = [] {
    for (int mode : {0, 1, 2}) {
      results r;
      int pulls = 0;
      completion_gate gate;
      std::atomic<int> retired{};
      std::stop_source stop;
      auto seq = ex::from_next<int>([&] {
        std::optional<int> item;
        if (++pulls <= 2)
          item = pulls;
        return inline_next<int>{item};
      });
      auto op = ex::subscribe(
          std::move(seq), slow_sink{{&r, stop.get_token()}, &gate, &retired});
      expect(pulls == 0);
      ex::start(op);
      expect(pulls == 1 && gate.pending() == 1u && !r.success);
      if (mode == 2)
        stop.request_stop();
      expect(gate.complete_one(mode == 1));
      if (!mode) {
        expect(retired == 1 && pulls == 2 && r.offers == 2);
        expect(gate.complete_one());
        expect(pulls == 3 && retired == 2 && r.success == 1);
      } else {
        expect(pulls == 1 && r.errors == (mode == 1) &&
               r.stopped == (mode == 2));
      }
      expect(r.success + r.errors + r.stopped == 1);
    }
  };
  "throwing set_next stops the source"_test = [] {
    results r;
    auto op =
        ex::subscribe(ex::iterate(std::vector{1, 2}), throw_sink{{&r, {}}});
    ex::start(op);
    expect(r.errors == 1 && r.offers == 1 && !r.success);
  };
  "pull sequence can grant multiple credits explicitly"_test = [] {
    observation out;
    completion_gate gate;
    auto s = ex::bounded_consume(
        ex::iterate(std::vector{1, 2, 3}),
        [&](int &, std::size_t) { return gated_process{&gate, nullptr}; }, 2u);
    auto op = ex::connect(std::move(s), sink{&out, {}});
    ex::start(op);
    expect(gate.pending() == 2u);
    while (gate.complete_one()) {
    }
    expect(out.terminals == 1 && out.report.completed == 3u);
  };
}
