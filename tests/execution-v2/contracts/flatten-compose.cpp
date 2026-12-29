#include "bounded-support.hpp"
#include <boost/ut.hpp>
#include <thread>

namespace {
using namespace test_support;
using namespace boost::ut;
struct terminal {
  using receiver_concept = ex::receiver_tag;
  int &state;
  void set_value() && noexcept { ++state; }
  void set_stopped() && noexcept { state = -1; }
  void set_error(auto &&) && noexcept { state = -2; }
};

template <class C> bool consume(C c, int total) {
  auto s = ex::merge_each(ex::sequence_one(ex::just(std::move(c))));
  int sum{};
  auto work = ex::bounded_consume(
      std::move(s),
      [&](int &x, std::size_t) {
        sum += x;
        return ex::just();
      },
      3);
  auto out = ex::sync_wait(std::move(work));
  return out && sum == total && std::get<0>(*out).completed == 2;
}

using signals =
    ex::completion_signatures<ex::set_value_t(), ex::set_stopped_t(),
                              ex::set_error_t(
                                  ex::consumption_error<std::exception_ptr>)>;
using erased =
    ex::any_sequence_of<ex::item_types<decltype(ex::just(0))>, signals>;
struct indexed : terminal {
  template <class T> void set_error(T e) && noexcept {
    using expected = ex::consumption_error<
        ex::consumption_error<ex::consumption_error<int>>>;
    if constexpr (std::same_as<T, expected>) {
      if (e.index == 0 && e.cause.index == 0 && e.cause.cause.index == 0)
        state = e.cause.cause.cause;
    }
  }
};
struct rejected {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<>;
  template <class R> auto subscribe(R r) && {
    throw 29;
    return ex::subscribe(ex::empty_sequence(), std::move(r));
  }
};
struct issue {
  issue() noexcept = default;
  issue(issue &&) noexcept = default;
  issue(const issue &) { throw 29; }
};
struct borrowed_failure {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<>;
  template <class>
  using terminal_signatures_for =
      ex::completion_signatures<ex::set_error_t(const issue &)>;
  template <class R> struct op {
    R r;
    using operation_state_concept = ex::operation_state_tag;
    void start() & noexcept {
      const issue error{};
      ex::set_error(std::move(r), error);
    }
  };
  template <class R> auto subscribe(R r) && { return op<R>{std::move(r)}; }
};
struct throwing_child {
  using sequence_sender_concept = ex::sequence_sender_tag;
  template <class> using item_types_for = ex::item_types<>;
  throwing_child() = default;
  throwing_child(throwing_child &&) { throw 37; }
  template <class R> auto subscribe(R r) && {
    return ex::subscribe(ex::empty_sequence(), std::move(r));
  }
};
struct exception_sink : terminal {
  template <class T> void set_error(T e) && noexcept {
    if constexpr (std::same_as<T, ex::consumption_error<std::exception_ptr>>) {
      if (e.index != 0 || !e.cause)
        return;
      try {
        std::rethrow_exception(e.cause);
      } catch (int n) {
        state += n;
      } catch (...) {
        state = -3;
      }
    }
  }
};
struct label : ex::forwarding_query_t {};
} // namespace

int main() {
  "two flatten operations keep all three error indices"_test = [] {
    int state{};
    auto bottom = ex::sequence_one(ex::just_error(73));
    auto middle = ex::sequence_one(ex::just(std::move(bottom)));
    auto top = ex::sequence_one(ex::just(std::move(middle)));
    auto seq = std::move(top) | ex::merge_each() | ex::merge_each();
    auto op =
        ex::connect(ex::ignore_all_values(std::move(seq)), indexed{{state}});
    ex::start(op);
    expect(state == 73);
  };
  "subscribe failure and empty child"_test = [] {
    int state{};
    auto run = [&](auto child) {
      auto seq = ex::merge_each(ex::sequence_one(ex::just(std::move(child))));
      auto op =
          ex::connect(ex::ignore_all_values(std::move(seq)), terminal{state});
      ex::start(op);
    };
    run(ex::empty_sequence());
    expect(state == 1);
    run(rejected{});
    expect(state == -2);
  };
  "forward a query across two scheduler contexts"_test = [] {
    ex::run_loop a, b;
    std::jthread first([&] { a.run(); });
    std::jthread second([&] { b.run(); });
    int result{};
    auto source = ex::sequence_one(ex::just(2)) | ex::flat_map([&](int n) {
                    auto work = ex::then(
                        ex::read_env([](const auto &env) noexcept {
                          return int(env.query(label{}));
                        }),
                        [&, n](int q) noexcept {
                          return std::this_thread::get_id() == first.get_id()
                                     ? q + n
                                     : -1;
                        });
                    return ex::sequence_one(ex::continues_on(
                        ex::starts_on(a.get_scheduler(), std::move(work)),
                        b.get_scheduler()));
                  });
    auto consumed = ex::bounded_consume(
        std::move(source),
        [&](int &v, std::size_t) {
          result = std::this_thread::get_id() == second.get_id() ? v : -2;
          return ex::just();
        },
        1);
    auto done = ex::sync_wait(
        ex::write_env(std::move(consumed), ex::prop{label{}, 40}));
    a.finish();
    b.finish();
    expect(done && result == 42);
  };
  "adapted inner reaches bounded_consume"_test = [] {
    auto c = ex::iterate(std::vector{1, 2}) | ex::adapt_each([](auto item) {
               return ex::then(std::move(item),
                               [](int i) noexcept { return i * 4; });
             });
    expect(consume(std::move(c), 12));
  };
  "buffer inner reaches bounded_consume"_test = [] {
    expect(consume(ex::buffer(ex::iterate(std::vector{3, 5}), 2), 8));
  };
  "erased child preserves exact empty environment"_test = [] {
    int state{};
    auto seq = ex::merge_each(
        ex::sequence_one(ex::just(erased(ex::iterate(std::vector{1, 2})))));
    auto op =
        ex::connect(ex::ignore_all_values(std::move(seq)), terminal{state});
    ex::start(op);
    expect(state == 1);
  };
  "throwing moves and error copies are indexed exceptions"_test = [] {
    auto check = [](auto seq, int expected) {
      int state{};
      auto op = ex::subscribe(std::move(seq), exception_sink{{state}});
      ex::start(op);
      expect(state == expected);
    };
    check(ex::flat_map(ex::sequence_one(ex::just()),
                       [] { return throwing_child{}; }),
          37);
    check(ex::merge_each(ex::sequence_one(ex::just(borrowed_failure{}))), 29);
  };
  "exception in factory reaches the terminal"_test = [] {
    int state{};
    auto s = ex::flat_map(ex::sequence_one(ex::just(1)), [](int) {
      throw 9;
      return ex::empty_sequence();
    });
    auto op = ex::connect(ex::ignore_all_values(std::move(s)), terminal{state});
    ex::start(op);
    expect(state == -2);
  };
}
